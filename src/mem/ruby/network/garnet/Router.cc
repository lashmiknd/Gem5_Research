


/*
 * Copyright (c) 2020 Advanced Micro Devices, Inc.
 * Copyright (c) 2020 Inria
 * Copyright (c) 2016 Georgia Institute of Technology
 * Copyright (c) 2008 Princeton University
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met: redistributions of source code must retain the above copyright
 * notice, this list of conditions and the following disclaimer;
 * redistributions in binary form must reproduce the above copyright
 * notice, this list of conditions and the following disclaimer in the
 * documentation and/or other materials provided with the distribution;
 * neither the name of the copyright holders nor the names of its
 * contributors may be used to endorse or promote products derived from
 * this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */


#include "mem/ruby/network/garnet/Router.hh"
#include "debug/RubyNetwork.hh"
#include "mem/ruby/network/garnet/CreditLink.hh"
#include "mem/ruby/network/garnet/GarnetNetwork.hh"
#include "mem/ruby/network/garnet/InputUnit.hh"
#include "mem/ruby/network/garnet/NetworkLink.hh"
#include "mem/ruby/network/garnet/OutputUnit.hh"
#include "mem/ruby/network/garnet/RoutingUnit.hh"


// Region stats variables (arrays for 24 regions)


const int NUM_REGIONS = 24; // Total number of regions in the system
int region_delta_reads[NUM_REGIONS] = {0};
int region_delta_writes[NUM_REGIONS] = {0};
int region_delta_inarb[NUM_REGIONS] = {0};
int region_delta_outarb[NUM_REGIONS] = {0};
int region_delta_xbar[NUM_REGIONS] = {0};
double region_interval_energy[NUM_REGIONS] = {0.0};
double region_percycle_energy[NUM_REGIONS] = {0.0};
double region_temperature[NUM_REGIONS] = {0.0};
double region_stress[NUM_REGIONS] = {0.0};


// ...existing code...

#ifdef PROACTIVE_GWO_EMA
// EMA storage for regional smoothing of congestion and aging. These arrays
// hold the running exponential moving averages for each region (indexed by
// region id 0..NUM_REGIONS-1). Controlled by PROACTIVE_GWO_EMA guard.
double region_ema_congestion[NUM_REGIONS] = {0.0};
double region_ema_aging[NUM_REGIONS] = {0.0};
// Default smoothing factor (alpha) for EMA: new = alpha*raw + (1-alpha)*prev
// Externally visible EMA alpha (external linkage) so other translation units
// can reference it when PROACTIVE_GWO_EMA is enabled.
extern const double REGION_EMA_ALPHA = 0.3;
#endif

// Forward declaration for neighbor region helper (ensure visible before collateStats)
std::vector<int> get_neighbor_regions(int region_idx);

// Define regions: NoI router and its connected routers/memctrls
struct Region {
    int noi_router;
    std::vector<int> chiplet_routers;
    std::vector<int> memctrls;
};

std::vector<Region> regions = {
    {64, {0,1,4,5}, {}},
    {65, {2,3,6,7}, {}},
    {66, {}, {0}},
    {67, {16,17,20,21}, {}},
    {68, {18,19,22,23}, {}},
    {69, {}, {1}},
    {70, {8,9,12,13}, {}},
    {71, {10,11,14,15}, {}},
    {72, {}, {2}},
    {73, {24,25,28,29}, {}},
    {74, {26,27,30,31}, {}},
    {75, {}, {3}},
    {76, {}, {4}},
    {77, {32,33,36,37}, {}},
    {78, {34,35,38,39}, {}},
    {79, {}, {5}},
    {80, {48,49,52,53}, {}},
    {81, {50,51,54,55}, {}},
    {82, {}, {6}},
    {83, {40,41,44,45}, {}},
    {84, {42,43,46,47}, {}},
    {85, {}, {7}},
    {86, {56,57,60,61}, {}},
    {87, {58,59,62,63}, {}}
};

std::vector<int> get_neighbor_regions(int region_idx) {
    // Each region's NoI router is regions[region_idx].noi_router
    // NoI routers are numbered 64..87 in a 4x6 mesh
    const int mesh_rows = 4;
    const int mesh_cols = 6;
    int n = regions[region_idx].noi_router;
    int pos = n - 64;
    int row = pos / mesh_cols;
    int col = pos % mesh_cols;
    std::vector<int> neighbors;
    // Up
    if (row > 0) {
        int up_n = 64 + (row-1)*mesh_cols + col;
        for (int i = 0; i < NUM_REGIONS; ++i) {
            if (regions[i].noi_router == up_n) { neighbors.push_back(i); break; }
        }
    }
    // Down
    if (row < mesh_rows-1) {
        int down_n = 64 + (row+1)*mesh_cols + col;
        for (int i = 0; i < NUM_REGIONS; ++i) {
            if (regions[i].noi_router == down_n) { neighbors.push_back(i); break; }
        }
    }
    // Left
    if (col > 0) {
        int left_n = 64 + row*mesh_cols + (col-1);
        for (int i = 0; i < NUM_REGIONS; ++i) {
            if (regions[i].noi_router == left_n) { neighbors.push_back(i); break; }
        }
    }
    // Right
    if (col < mesh_cols-1) {
        int right_n = 64 + row*mesh_cols + (col+1);
        for (int i = 0; i < NUM_REGIONS; ++i) {
            if (regions[i].noi_router == right_n) { neighbors.push_back(i); break; }
        }
    }
    return neighbors;
}

namespace gem5
{

namespace ruby
{

namespace garnet
{

Router::Router(const Params &p)
    : BasicRouter(p), Consumer(this), m_latency(p.latency),
        m_virtual_networks(p.virt_nets), m_vc_per_vnet(p.vcs_per_vnet),
        m_num_vcs(m_virtual_networks * m_vc_per_vnet), m_bit_width(p.width),
        m_network_ptr(nullptr), routingUnit(this), switchAllocator(this),
        crossbarSwitch(this), m_router_age(0.0), m_router_temp(25.0), m_router_stress(0.0)
{
    m_input_unit.clear();
    m_output_unit.clear();
    m_wakeup_count = 0;
    m_router_age = 0.0;
    m_router_temp = 25.0; // Initial temperature (ambient, °C)
    m_router_stress = 0.0;
}

void
Router::init()
{
    BasicRouter::init();

    switchAllocator.init();
    crossbarSwitch.init();
}

void
Router::wakeup()
{
    DPRINTF(RubyNetwork, "Router %d woke up\n", m_id);
    assert(clockEdge() == curTick());

    // Track wakeup count
    //m_wakeup_count++;
    //printf("Router %d wakeup called %lu times\n", m_id, m_wakeup_count);

    // Record stats every cycle
    collateStats();

    // --- Proactive sampling: collect per-router buffer occupancy and activity
    // Compute total buffer occupancy across input virtual channels
    int total_buffers = 0;
    int occupied = 0;
    double total_activity = 0.0;
    for (int i = 0; i < m_input_unit.size(); ++i) {
        InputUnit *iu = m_input_unit[i].get();
        // Sum buffer sizes across VCs
    int vcs = get_vc_per_vnet() * get_num_vnets();
        for (int vc = 0; vc < vcs; ++vc) {
            occupied += iu->getVirtualChannel(vc).getBufferSize();
            total_buffers += 1; // counting VCs as buffer slots (approx)
        }
        // Activity: sum reads+writes across vnets
    for (int v = 0; v < get_num_vnets(); ++v) {
            total_activity += iu->get_buf_read_activity(v);
            total_activity += iu->get_buf_write_activity(v);
        }
    }

    uint8_t buffer_occupancy_percent = 0;
    if (total_buffers > 0) {
        // Scale occupancy to 0..100
        double frac = static_cast<double>(occupied) / static_cast<double>(total_buffers);
        if (frac > 1.0) frac = 1.0;
        buffer_occupancy_percent = static_cast<uint8_t>(frac * 100.0);
    }

    // Normalize activity into 0..100 by a heuristic scaling (clamp)
    double activity_norm = total_activity; // this is heuristic; fine for baseline
    if (activity_norm > 100.0)
        activity_norm = 100.0;
    uint8_t activity_percent = static_cast<uint8_t>(activity_norm);

    // Sample into the routing unit history
    routingUnit.sample_and_update_history(buffer_occupancy_percent, activity_percent);

#ifdef PROACTIVE_GWO
    // Run predictor (it will internally check sample interval)
    routingUnit.run_proactive_predictor();
#endif

    // check for incoming flits
    for (int inport = 0; inport < m_input_unit.size(); inport++) {
        m_input_unit[inport]->wakeup();
    }

    // check for incoming credits
    // Note: the credit update is happening before SA
    // buffer turnaround time =
    //     credit traversal (1-cycle) + SA (1-cycle) + Link Traversal (1-cycle)
    // if we want the credit update to take place after SA, this loop should
    // be moved after the SA request
    for (int outport = 0; outport < m_output_unit.size(); outport++) {
        m_output_unit[outport]->wakeup();
    }

    // Switch Allocation
    switchAllocator.wakeup();

    // Switch Traversal
    crossbarSwitch.wakeup();
}

void
Router::addInPort(PortDirection inport_dirn,
                  NetworkLink *in_link, CreditLink *credit_link)
{
    fatal_if(in_link->bitWidth != m_bit_width, "Widths of link %s(%d)does"
            " not match that of Router%d(%d). Consider inserting SerDes "
            "Units.", in_link->name(), in_link->bitWidth, m_id, m_bit_width);

    int port_num = m_input_unit.size();
    InputUnit *input_unit = new InputUnit(port_num, inport_dirn, this);

    input_unit->set_in_link(in_link);
    input_unit->set_credit_link(credit_link);
    in_link->setLinkConsumer(this);
    in_link->setVcsPerVnet(get_vc_per_vnet());
    credit_link->setSourceQueue(input_unit->getCreditQueue(), this);
    credit_link->setVcsPerVnet(get_vc_per_vnet());

    m_input_unit.push_back(std::shared_ptr<InputUnit>(input_unit));

    routingUnit.addInDirection(inport_dirn, port_num);
}

void
Router::addOutPort(PortDirection outport_dirn,
                   NetworkLink *out_link,
                   std::vector<NetDest>& routing_table_entry, int link_weight,
                   CreditLink *credit_link, uint32_t consumerVcs)
{
    fatal_if(out_link->bitWidth != m_bit_width, "Widths of units do not match."
            " Consider inserting SerDes Units");

    int port_num = m_output_unit.size();
    OutputUnit *output_unit = new OutputUnit(port_num, outport_dirn, this,
                                             consumerVcs);

    output_unit->set_out_link(out_link);
    output_unit->set_credit_link(credit_link);
    credit_link->setLinkConsumer(this);
    credit_link->setVcsPerVnet(consumerVcs);
    out_link->setSourceQueue(output_unit->getOutQueue(), this);
    out_link->setVcsPerVnet(consumerVcs);

    m_output_unit.push_back(std::shared_ptr<OutputUnit>(output_unit));

    routingUnit.addRoute(routing_table_entry);
    routingUnit.addWeight(link_weight);
    routingUnit.addOutDirection(outport_dirn, port_num);
}

PortDirection
Router::getOutportDirection(int outport)
{
    return m_output_unit[outport]->get_direction();
}

PortDirection
Router::getInportDirection(int inport)
{
    return m_input_unit[inport]->get_direction();
}

int
Router::route_compute(RouteInfo route, int inport, PortDirection inport_dirn)
{
    return routingUnit.outportCompute(route, inport, inport_dirn);
}

void
Router::grant_switch(int inport, flit *t_flit)
{
    crossbarSwitch.update_sw_winner(inport, t_flit);
}

void
Router::schedule_wakeup(Cycles time)
{
    // wake up after time cycles
    scheduleEvent(time);
}

std::string
Router::getPortDirectionName(PortDirection direction)
{
    // PortDirection is actually a string
    // If not, then this function should add a switch
    // statement to convert direction to a string
    // that can be printed out
    return direction;
}

void
Router::regStats()
{
    BasicRouter::regStats();

    m_buffer_reads
        .name(name() + ".buffer_reads")
        .flags(statistics::nozero)
    ;

    m_buffer_writes
        .name(name() + ".buffer_writes")
        .flags(statistics::nozero)
    ;

    m_crossbar_activity
        .name(name() + ".crossbar_activity")
        .flags(statistics::nozero)
    ;

    m_sw_input_arbiter_activity
        .name(name() + ".sw_input_arbiter_activity")
        .flags(statistics::nozero)
    ;

    m_sw_output_arbiter_activity
        .name(name() + ".sw_output_arbiter_activity")
        .flags(statistics::nozero)
    ;
}

void
Router::collateStats()
{
    // Clear the stats file exactly once, before the first append
    static bool stats_file_cleared = false;
    if (!stats_file_cleared) {
        if (FILE* fclear = fopen("src/mem/ruby/network/garnet/collated_router_stats.txt", "w")) {
            fclose(fclear);
            // Display the calculated region_delta_reads values
            // std::cout << "Region Delta Reads: ";
            // for (int r = 0; r < NUM_REGIONS; ++r) {
            //     std::cout << "[" << r << ": " << region_delta_reads[r] << "] ";
            // }
            // std::cout << std::endl;
        }
        stats_file_cleared = true;
    }

    for (int j = 0; j < m_virtual_networks; j++) {
        for (int i = 0; i < m_input_unit.size(); i++) {
            m_buffer_reads += m_input_unit[i]->get_buf_read_activity(j);
            m_buffer_writes += m_input_unit[i]->get_buf_write_activity(j);
        }
    }

    m_sw_input_arbiter_activity = switchAllocator.get_input_arbiter_activity();
    m_sw_output_arbiter_activity =
        switchAllocator.get_output_arbiter_activity();
    m_crossbar_activity = crossbarSwitch.get_crossbar_activity();

    // ----- DELTAS (interval activities only) -----
    const uint64_t cur_reads  = (uint64_t)m_buffer_reads.value();
    const uint64_t cur_writes = (uint64_t)m_buffer_writes.value();
    const uint64_t cur_inarb  = (uint64_t)m_sw_input_arbiter_activity.value();
    const uint64_t cur_outarb = (uint64_t)m_sw_output_arbiter_activity.value();
    const uint64_t cur_xbar   = (uint64_t)m_crossbar_activity.value();

    const uint64_t d_reads  = cur_reads  - m_prev_buf_reads;
    const uint64_t d_writes = cur_writes - m_prev_buf_writes;
    const uint64_t d_inarb  = cur_inarb  - m_prev_in_arb;
    const uint64_t d_outarb = cur_outarb - m_prev_out_arb;
    const uint64_t d_xbar   = cur_xbar   - m_prev_xbar;

    m_prev_buf_reads = cur_reads;
    m_prev_buf_writes = cur_writes;
    m_prev_in_arb = cur_inarb;
    m_prev_out_arb = cur_outarb;
    m_prev_xbar = cur_xbar;

    // ----- interval length in *cycles* (works on every gem5) -----
    Cycles dc;
    if (m_last_temp_cycle == 0) dc = Cycles(1);     // assume 1 cycle for the first interval
    else                         dc = curCycle() - m_last_temp_cycle;
    m_last_temp_cycle = curCycle();
    //const double dt_cyc = std::max<double>(1.0, (double)dc);  // guard against 0

    // ENERGY MODEL (nJ-scale so movement is visible)
    const double E_buf_rd = 2.00e-9;  // 2.0 nJ per buffer read
    const double E_buf_wr = 2.00e-9;  // 2.0 nJ per buffer write
    const double E_inarb  = 0.50e-9;  // 0.5 nJ per input-arbiter activity
    const double E_outarb = 0.50e-9;  // 0.5 nJ per output-arbiter activity
    const double E_xbar   = 1.00e-9;  // 1.0 nJ per crossbar activity

    const double dE = d_reads*E_buf_rd + d_writes*E_buf_wr +
                    d_inarb*E_inarb + d_outarb*E_outarb + d_xbar*E_xbar; // Joules

    // PER-CYCLE RC (no SimClock usage; we run in cycles)
    //Cycles dc = (m_last_temp_cycle == Cycles(0)) ? Cycles(1) : (curCycle() - m_last_temp_cycle);
    //m_last_temp_cycle = curCycle();
    const double dt_cyc = std::max<double>(1.0, (double)dc);

    const double T_ambient = 25.0;    // °C
    const double R_th_cyc  = 500;   // bigger -> bigger steady-state ΔT
    const double C_th_cyc  = 1.00e-7;    // smaller -> faster response (visible jumps)

    // Treat dE/dt_cyc as energy-per-cycle "power"
    const double P_cyc = dE / dt_cyc;
    const double dT    = (dt_cyc / C_th_cyc) * (P_cyc - (m_router_temp - T_ambient)/R_th_cyc);
    m_router_temp += dT;

    // keep within sane bounds
    if (m_router_temp < T_ambient) m_router_temp = T_ambient;
    if (m_router_temp > 120.0)     m_router_temp = 120.0;

    m_router_age_j += dE;
    m_router_stress = m_router_temp * m_router_age_j;

    // ----- log only when something happened in this interval -----
    const bool any_delta = d_reads || d_writes || d_inarb || d_outarb || d_xbar;
    if (any_delta) {
        if (FILE *f = fopen("src/mem/ruby/network/garnet/collated_router_stats.txt", "a")) {
            fprintf(f, "Tick: %lu\n", (unsigned long)curTick());
            fprintf(f, "dE(nJ)=%.3f, dT(C)=%.4f\n", dE*1e9, dT);
            fprintf(f, "RouterID: %d\n", m_id);
            fprintf(f, "DeltaReads: %llu\n", (unsigned long long)d_reads);
            fprintf(f, "DeltaWrites: %llu\n", (unsigned long long)d_writes);
            fprintf(f, "DeltaInArb: %llu\n", (unsigned long long)d_inarb);
            fprintf(f, "DeltaOutArb: %llu\n", (unsigned long long)d_outarb);
            fprintf(f, "DeltaXbar: %llu\n", (unsigned long long)d_xbar);
            fprintf(f, "IntervalEnergy: %.3f nJ\n", dE * 1e9);
            fprintf(f, "PerCycleEnergy: %.3f pJ/cyc\n", (P_cyc * 1e12));
            fprintf(f, "Temperature: %.2f C\n", m_router_temp);
            fprintf(f, "Stress(J*C): %.6e\n", m_router_stress);
            fprintf(f, "---\n");
            fclose(f);
        }

        if (region_data_collected == 1) {
            // Region data has already been collected, skip region stats update
            // Display the calculated region_delta_reads values
            // std::cout << "Region Delta Reads: ";
            // for (int r = 0; r < NUM_REGIONS; ++r) {
            //     std::cout << "[" << r << ": " << region_delta_reads[r] << "] ";
            // }
            // std::cout << std::endl;
            // Store the calculated region_delta_reads values in a file
            FILE* freg = fopen("src/mem/ruby/network/garnet/file_region_collated_stats.txt", "a");
            if (freg) {
                fprintf(freg, "Tick: %lu\n", (unsigned long)curTick());
                for (int r = 0; r < NUM_REGIONS; ++r) {
                    int cluster_size = 1 + regions[r].chiplet_routers.size(); // NoI + chiplet routers
                    int buffer_occupancy = region_delta_reads[r] + region_delta_writes[r];
                    double region_congestion = 0.0;
                    if (cluster_size > 0) region_congestion = static_cast<double>(buffer_occupancy) / cluster_size;
                    // Normalization for bandwidth utility
                    const double max_congestion = 1000.0; // Tune this value as needed
                    double norm_congestion = std::min(region_congestion / max_congestion, 1.0);
                    int aging = region_delta_xbar[r]; // We'll update this below
                    double avg_temp = 0.0;
                    if (cluster_size > 0) avg_temp = region_temperature[r] / cluster_size;

                    // Find max delta_xbar for aging in region
                    aging = 0;
                    // For NoI router
                    if (regions[r].noi_router >= 0 && regions[r].noi_router < 88) {
                        aging = std::max(aging, region_delta_xbar[r]);
                    }
                    // For chiplet routers
                    for (size_t i = 0; i < regions[r].chiplet_routers.size(); ++i) {
                        int chiplet_id = regions[r].chiplet_routers[i];
                        if (chiplet_id >= 0 && chiplet_id < NUM_REGIONS*4) {
                            aging = std::max(aging, region_delta_xbar[r]); // This assumes region_delta_xbar accumulates all xbar for region
                        }
                    }

                    // Calculate region utilities
                    std::vector<int> neighbors = get_neighbor_regions(r);
                    double neighbor_congestion_sum = 0.0;
                    double neighbor_bw_sum = 0.0;
                    for (size_t ni = 0; ni < neighbors.size(); ++ni) {
                        int nidx = neighbors[ni];
                        int n_cluster_size = 1 + regions[nidx].chiplet_routers.size();
                        int n_buffer_occupancy = region_delta_reads[nidx] + region_delta_writes[nidx];
                        double n_congestion = n_cluster_size > 0 ? static_cast<double>(n_buffer_occupancy) / n_cluster_size : 0.0;
                        double n_norm_congestion = std::min(n_congestion / max_congestion, 1.0);
                        neighbor_congestion_sum += n_congestion;
                        neighbor_bw_sum += (1.0 - n_norm_congestion);
                    }
                    double avg_neighbor_congestion = neighbors.size() > 0 ? neighbor_congestion_sum / neighbors.size() : 0.0;
                    double avg_neighbor_bw = neighbors.size() > 0 ? neighbor_bw_sum / neighbors.size() : 0.0;

                    // Latency-centric utility
                    double utility_lat = 1.0 / (1.0 + region_congestion + avg_neighbor_congestion);
                    // Bandwidth-centric utility (normalized)
                    double region_bw = 1.0 - norm_congestion;
                    double utility_bw = region_bw * avg_neighbor_bw;
                    // Clamp to [0,1]
                    utility_bw = std::max(0.0, std::min(utility_bw, 1.0));
                    // Combined utility (alpha = 0.5)
                    double alpha = 0.5;
                    double utility_combined = alpha * utility_lat + (1.0 - alpha) * utility_bw;

                    fprintf(freg, "Region %d: Congestion=%.4f, Aging=%d, AvgTemperature=%.2f, Utility_lat=%.4f, Utility_bw=%.4f, Utility_combined=%.4f\n", r, region_congestion, aging, avg_temp, utility_lat, utility_bw, utility_combined);
                }
                fprintf(freg, "---\n");
                fclose(freg);

                // Reset all region stats arrays to zero
                for (int r = 0; r < NUM_REGIONS; ++r) {
                    region_delta_reads[r] = 0;
                    region_delta_writes[r] = 0;
                    region_delta_inarb[r] = 0;
                    region_delta_outarb[r] = 0;
                    region_delta_xbar[r] = 0;
                    region_temperature[r] = 0.0;
                    region_stress[r] = 0.0;
                }
            }

            region_data_collected=0; // Reset flag
        } else {
            // Region data not yet collected, perform region stats update
            // For each region, check if this router belongs to it and update all region stats
            for (int r = 0; r < NUM_REGIONS; ++r) {
                bool belongs = false;
                if (regions[r].noi_router == m_id) {
                    belongs = true;
                } else if (std::find(regions[r].chiplet_routers.begin(), regions[r].chiplet_routers.end(), m_id) != regions[r].chiplet_routers.end()) {
                    belongs = true;
                }
                // If you want to include memctrls, add similar logic here
                if (belongs) {
                    region_delta_reads[r] += d_reads;
                    region_delta_writes[r] += d_writes;
                    region_delta_inarb[r] += d_inarb;
                    region_delta_outarb[r] += d_outarb;
                    region_delta_xbar[r] += d_xbar;
                    region_temperature[r] += (m_router_temp/5);
                    region_stress[r] += m_router_stress;
                }
            }

        }
    }
}

void
Router::resetStats()
{
    for (int i = 0; i < m_input_unit.size(); i++) {
            m_input_unit[i]->resetStats();
    }

    crossbarSwitch.resetStats();
    switchAllocator.resetStats();
}

void
Router::printFaultVector(std::ostream& out)
{
    int temperature_celcius = BASELINE_TEMPERATURE_CELCIUS;
    int num_fault_types = m_network_ptr->fault_model->number_of_fault_types;
    float fault_vector[num_fault_types];
    get_fault_vector(temperature_celcius, fault_vector);
    out << "Router-" << m_id << " fault vector: " << std::endl;
    for (int fault_type_index = 0; fault_type_index < num_fault_types;
         fault_type_index++) {
        out << " - probability of (";
        out <<
        m_network_ptr->fault_model->fault_type_to_string(fault_type_index);
        out << ") = ";
        out << fault_vector[fault_type_index] << std::endl;
    }
}

void
Router::printAggregateFaultProbability(std::ostream& out)
{
    int temperature_celcius = BASELINE_TEMPERATURE_CELCIUS;
    float aggregate_fault_prob;
    get_aggregate_fault_probability(temperature_celcius,
                                    &aggregate_fault_prob);
    out << "Router-" << m_id << " fault probability: ";
    out << aggregate_fault_prob << std::endl;
}

bool
Router::functionalRead(Packet *pkt, WriteMask &mask)
{
    bool read = false;
    if (crossbarSwitch.functionalRead(pkt, mask))
        read = true;

    for (uint32_t i = 0; i < m_input_unit.size(); i++) {
        if (m_input_unit[i]->functionalRead(pkt, mask))
            read = true;
    }

    for (uint32_t i = 0; i < m_output_unit.size(); i++) {
        if (m_output_unit[i]->functionalRead(pkt, mask))
            read = true;
    }

    return read;
}

uint32_t
Router::functionalWrite(Packet *pkt)
{
    uint32_t num_functional_writes = 0;
    num_functional_writes += crossbarSwitch.functionalWrite(pkt);

    for (uint32_t i = 0; i < m_input_unit.size(); i++) {
        num_functional_writes += m_input_unit[i]->functionalWrite(pkt);
    }

    for (uint32_t i = 0; i < m_output_unit.size(); i++) {
        num_functional_writes += m_output_unit[i]->functionalWrite(pkt);
    }

    return num_functional_writes;
}

} // namespace garnet
} // namespace ruby
} // namespace gem5
