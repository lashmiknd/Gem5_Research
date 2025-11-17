/*
 * Copyright (c) 2008 Princeton University
 * Copyright (c) 2016 Georgia Institute of Technology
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


#include "mem/ruby/network/garnet/RoutingUnit.hh"

#include "base/cast.hh"
#include "base/compiler.hh"
#include "debug/RubyNetwork.hh"
#include "mem/ruby/network/garnet/InputUnit.hh"
#include "mem/ruby/network/garnet/Router.hh"
#include "mem/ruby/slicc_interface/Message.hh"
#include <iostream>
#include <fstream>
#include <unistd.h>
#include "mem/mem_ctrl.hh"
#include "mem/ruby/network/garnet/flit.hh"

#include "mem/ruby/network/garnet/RoutingGWO.hh"
#ifdef PROACTIVE_GWO
#include "mem/ruby/network/garnet/SimplePredictor.hh"
#endif

#ifdef PROACTIVE_GWO_EMA
// EMA arrays and alpha are defined in Router.cc when PROACTIVE_GWO_EMA is
// enabled. Declare them extern here so we can update/use the running EMAs.
extern double region_ema_congestion[];
extern double region_ema_aging[];
extern const double REGION_EMA_ALPHA;
#endif

#include <map>
static std::map<int, int> packet_qos_map;
#include <sstream>
#include <string>
#include <cstring>
#include <tuple>
#include <limits>
#include <algorithm>

// Simple region stats structure
struct RegionStats {
    double congestion = 0.0;
    double latency = 0.0; // Utility_lat
    double bandwidth = 0.0; // Utility_bw
    double aging = 0.0; // Aging
    double combined = 0.0; // Utility_combined
};

// Parse the region collated stats file and return latest stats per region
static std::map<int, RegionStats>
parseRegionStatsFile(const std::string &path)
{
    std::map<int, RegionStats> stats;
    std::ifstream file(path);
    if (!file.is_open())
        return stats;

    std::string line;
    while (std::getline(file, line)) {
        if (line.rfind("Region", 0) == 0) {
            // Example line:
            // Region 0: Congestion=15872.0000, Aging=359, AvgTemperature=746.25, Utility_lat=0.0001, ...
            std::istringstream iss(line);
            std::string token;
            iss >> token; // "Region"
            int rid = -1;
            iss >> rid; // region id (may include trailing ':')
            // remove trailing ':' if present in remaining line
            size_t pos_colon = line.find(":");
            if (pos_colon == std::string::npos) continue;
            std::string rest = line.substr(pos_colon + 1);

            double congestion = 0.0;
            double util_lat = 0.0;
            double util_bw = 0.0;
            double util_combined = 0.0;
            double aging = 0.0;

            size_t p = rest.find("Congestion=");
            if (p != std::string::npos) {
                p += strlen("Congestion=");
                congestion = atof(rest.c_str() + p);
            }
            p = rest.find("Utility_lat=");
            if (p != std::string::npos) {
                p += strlen("Utility_lat=");
                util_lat = atof(rest.c_str() + p);
            }
            p = rest.find("Utility_bw=");
            if (p != std::string::npos) {
                p += strlen("Utility_bw=");
                util_bw = atof(rest.c_str() + p);
            }
            p = rest.find("Utility_combined=");
            if (p != std::string::npos) {
                p += strlen("Utility_combined=");
                util_combined = atof(rest.c_str() + p);
            }
            p = rest.find("Aging=");
            if (p != std::string::npos) {
                p += strlen("Aging=");
                aging = atof(rest.c_str() + p);
            }
            if (rid >= 0) {
                stats[rid].congestion = congestion;
                stats[rid].latency = util_lat;
                stats[rid].bandwidth = util_bw;
                stats[rid].aging = aging;
                stats[rid].combined = util_combined;
            }
        }
    }
    file.close();
    return stats;
}

// Map router id to region id using hardcoded region definitions
static int getRegionForRouter(int router_id)
{
    // Define mapping consistent with regions used elsewhere
    static std::map<int, int> router_region_map;
    if (router_region_map.empty()) {
        // region 0
        router_region_map[64] = 0; router_region_map[0] = 0; router_region_map[1] = 0; router_region_map[4] = 0; router_region_map[5] = 0;
        router_region_map[65] = 1; router_region_map[2] = 1; router_region_map[3] = 1; router_region_map[6] = 1; router_region_map[7] = 1;
        router_region_map[66] = 2; router_region_map[67] = 3; router_region_map[16] = 3; router_region_map[17] = 3; router_region_map[20] = 3; router_region_map[21] = 3;
        router_region_map[68] = 4; router_region_map[18] = 4; router_region_map[19] = 4; router_region_map[22] = 4; router_region_map[23] = 4;
        router_region_map[69] = 5;
        router_region_map[70] = 6; router_region_map[8] = 6; router_region_map[9] = 6; router_region_map[12] = 6; router_region_map[13] = 6;
        router_region_map[71] = 7; router_region_map[10] = 7; router_region_map[11] = 7; router_region_map[14] = 7; router_region_map[15] = 7;
        router_region_map[72] = 8;
        router_region_map[73] = 9; router_region_map[24] = 9; router_region_map[25] = 9; router_region_map[28] = 9; router_region_map[29] = 9;
        router_region_map[74] = 10; router_region_map[26] = 10; router_region_map[27] = 10; router_region_map[30] = 10; router_region_map[31] = 10;
        router_region_map[75] = 11;
        router_region_map[76] = 12;
        router_region_map[77] = 13; router_region_map[32] = 13; router_region_map[33] = 13; router_region_map[36] = 13; router_region_map[37] = 13;
        router_region_map[78] = 14; router_region_map[34] = 14; router_region_map[35] = 14; router_region_map[38] = 14; router_region_map[39] = 14;
        router_region_map[79] = 15;
        router_region_map[80] = 16; router_region_map[48] = 16; router_region_map[49] = 16; router_region_map[52] = 16; router_region_map[53] = 16;
        router_region_map[81] = 17; router_region_map[50] = 17; router_region_map[51] = 17; router_region_map[54] = 17; router_region_map[55] = 17;
        router_region_map[82] = 18;
        router_region_map[83] = 19; router_region_map[40] = 19; router_region_map[41] = 19; router_region_map[44] = 19; router_region_map[45] = 19;
        router_region_map[84] = 20; router_region_map[42] = 20; router_region_map[43] = 20; router_region_map[46] = 20; router_region_map[47] = 20;
        router_region_map[85] = 21;
        router_region_map[86] = 22; router_region_map[56] = 22; router_region_map[57] = 22; router_region_map[60] = 22; router_region_map[61] = 22;
        router_region_map[87] = 23; router_region_map[58] = 23; router_region_map[59] = 23; router_region_map[62] = 23; router_region_map[63] = 23;
    }
    if (router_region_map.count(router_id))
        return router_region_map[router_id];
    return -1;
}

// Parse the router topology dump produced in m5out and map
// Router <id> outport <o> -> dest(router:<nid]
static std::map<int, std::map<int, int>>
parseRouterTopology(const std::string &path)
{
    static std::map<int, std::map<int, int>> topo_cache;
    // If already parsed, return cache
    if (!topo_cache.empty())
        return topo_cache;

    std::ifstream file(path);
    if (!file.is_open())
        return topo_cache;

    std::string line;
    while (std::getline(file, line)) {
        // Expect lines like: Router 84 outport 4 -> dest(router:73]
        if (line.rfind("Router", 0) == 0) {
            std::istringstream iss(line);
            std::string tmp;
            int router = -1;
            int outport = -1;
            // read "Router" <router>
            iss >> tmp >> router;
            // read "outport" <outport>
            iss >> tmp >> outport;
            // now find dest(router:<id]
            size_t p = line.find("dest(router:");
            if (p != std::string::npos) {
                p += strlen("dest(router:");
                int nid = atoi(line.c_str() + p);
                if (router >= 0 && outport >= 0) {
                    topo_cache[router][outport] = nid;
                }
            }
        }
    }
    file.close();
    return topo_cache;
}

// Get next hop router for given router id and outport using parsed topology
static int
getNextHopRouterFromTopology(int router_id, int outport)
{
    static std::map<int, std::map<int, int>> topo = parseRouterTopology("m5out/router_topology.txt");
    if (topo.count(router_id) && topo[router_id].count(outport))
        return topo[router_id][outport];
    return -1;
}

// NOTE: Delta thresholds and penalty/boost tunables are now per-router
// members in RoutingUnit and initialized with sensible defaults. The
// old static constants were not compatible with predictor output ranges
// (0..100 and 0..1) and have been removed.

// Given per-link (link, congestion, age) tuples, pick the delta-best link.
static int
pickDeltaFromLinkVals(const std::vector<std::tuple<int, double, double>> &link_vals)
{
    if (link_vals.empty()) return -1;

    double min_cong = std::numeric_limits<double>::max();
    double max_cong = 0.0;
    double min_age = std::numeric_limits<double>::max();
    double max_age = 0.0;
    for (auto &t : link_vals) {
        double cong = std::get<1>(t);
        double age = std::get<2>(t);
        if (cong < min_cong) min_cong = cong;
        if (cong > max_cong) max_cong = cong;
        if (age < min_age) min_age = age;
        if (age > max_age) max_age = age;
    }

    const double w_cong = 0.5;
    const double w_age = 0.5;
    int best_link = -1;
    double best_score = std::numeric_limits<double>::max();

    for (auto &t : link_vals) {
        int link = std::get<0>(t);
        double cong = std::get<1>(t);
        double age = std::get<2>(t);

        double norm_cong;
        if (min_cong == std::numeric_limits<double>::max()) {
            norm_cong = 10.0;
        } else if (max_cong == min_cong) {
            norm_cong = 5.5;
        } else {
            norm_cong = 1.0 + (cong - min_cong) * 9.0 / (max_cong - min_cong);
        }

        double norm_age;
        if (min_age == std::numeric_limits<double>::max()) {
            norm_age = 10.0;
        } else if (max_age == min_age) {
            norm_age = 5.5;
        } else {
            norm_age = 1.0 + (age - min_age) * 9.0 / (max_age - min_age);
        }

        double score = w_cong * norm_cong + w_age * norm_age;
        if (score < best_score) {
            best_score = score;
            best_link = link;
        }
    }
    return best_link;
}

bool region_data_collected = 0;
int g_dest_router = -1;
int current_router = -1;
static bool memstats_file_cleared = false;
// Router activity counter for region/global stats collection
int router_activity_counter = 0;

namespace gem5
{

namespace ruby
{

namespace garnet
{

    // Collect cumulative stats for each region
    void collectRegionStats() {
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

        // Parse collated_router_stats.txt and sum DeltaReads for routers in each region
        std::ifstream router_stats_file("src/mem/ruby/network/garnet/collated_router_stats.txt");
        // Track last processed position for each router
        static std::map<int, long> last_router_pos; // router_id -> last processed file position
        struct RouterStats {
            int DeltaReads = 0;
            int DeltaWrites = 0;
            int DeltaInArb = 0;
            int DeltaOutArb = 0;
            int DeltaXbar = 0;
            double Temperature = 0.0;
            double Stress = 0.0;
        };

    }

RoutingUnit::RoutingUnit(Router *router)
{
    m_router = router;
    m_routing_table.clear();
    m_weight_table.clear();
    // Initialize lightweight GWO prototype configuration with safe defaults.
    // Default is disabled; opt-in enabled via per-router flag.
    enable_gwo = true;           // keep prototype opt-in
    gwo_update_interval = 1000;   // refresh/update interval in router ticks
    gwo_w_alpha = 0.4;            // default weight for latency-sensitive utility
    gwo_w_beta = 0.4;             // default weight for bandwidth-sensitive utility
    gwo_w_delta = 0.2;            // default weight for congestion/aging avoidance
    // Initialize proactive history buffers to zero
    for (int i = 0; i < RoutingUnit::ProactiveWindowSize; ++i) {
        m_congestion_history[i] = 0;
        m_aging_history[i] = 0;
    }
    m_history_index = 0;
#ifdef PROACTIVE_GWO
    // create a simple predictor (window size matches buffer)
    m_predictor = new SimplePredictor(ProactiveWindowSize, 5); // sample_interval=5
    m_predicted_congestion = 0;
    m_predicted_aging = 0.0f;
#endif
}

void
RoutingUnit::addRoute(std::vector<NetDest>& routing_table_entry)
{
    if (routing_table_entry.size() > m_routing_table.size()) {
        m_routing_table.resize(routing_table_entry.size());
    }
    for (int v = 0; v < routing_table_entry.size(); v++) {
        m_routing_table[v].push_back(routing_table_entry[v]);
    }
}

void
RoutingUnit::addWeight(int link_weight)
{
    m_weight_table.push_back(link_weight);
}

bool
RoutingUnit::supportsVnet(int vnet, std::vector<int> sVnets)
{
    // If all vnets are supported, return true
    if (sVnets.size() == 0) {
        return true;
    }

    // Find the vnet in the vector, return true
    if (std::find(sVnets.begin(), sVnets.end(), vnet) != sVnets.end()) {
        return true;
    }

    // Not supported vnet
    return false;
}

void
RoutingUnit::sample_and_update_history(uint8_t buffer_occupancy_percent,
                                       uint8_t activity_percent)
{
    // Clip inputs to 0..100 range for safety
    if (buffer_occupancy_percent > 100)
        buffer_occupancy_percent = 100;
    if (activity_percent > 100)
        activity_percent = 100;

    m_congestion_history[m_history_index] = buffer_occupancy_percent;
    m_aging_history[m_history_index] = activity_percent;

    m_history_index = (m_history_index + 1) % ProactiveWindowSize;
}

void
RoutingUnit::get_history_arrays(std::array<uint8_t, RoutingUnit::ProactiveWindowSize> &out_cong,
                                std::array<uint8_t, RoutingUnit::ProactiveWindowSize> &out_age) const
{
    // Return histories in chronological order: oldest first, newest last
    int idx = m_history_index; // next write index = oldest element
    for (int i = 0; i < ProactiveWindowSize; ++i) {
        out_cong[i] = m_congestion_history[idx];
        out_age[i] = m_aging_history[idx];
        idx = (idx + 1) % ProactiveWindowSize;
    }
}

#ifdef PROACTIVE_GWO
void
RoutingUnit::run_proactive_predictor()
{
    if (!m_predictor)
        return;

    // Let predictor decide whether to run this tick
    if (!m_predictor->tick_and_check())
        return;

    std::array<uint8_t, ProactiveWindowSize> cong;
    std::array<uint8_t, ProactiveWindowSize> age;
    get_history_arrays(cong, age);

    m_predicted_congestion = m_predictor->predict_congestion(cong.data(), ProactiveWindowSize);
    m_predicted_aging = m_predictor->predict_aging(age.data(), ProactiveWindowSize);
}
#endif

#ifndef PROACTIVE_GWO
// No-op when proactive feature is disabled
void
RoutingUnit::run_proactive_predictor()
{
    // Intentionally empty
}
#endif

/*
 * This is the default routing algorithm in garnet.
 * The routing table is populated during topology creation.
 * Routes can be biased via weight assignments in the topology file.
 * Correct weight assignments are critical to provide deadlock avoidance.
 */
int
RoutingUnit::lookupRoutingTable(int vnet, NetDest msg_destination, int dest_router)
{
    // Print the routing table for this vnet to a file

    // std::string fname = "routing_table_router" + std::to_string(m_router->get_id()) + "_vnet" + std::to_string(vnet) + ".txt";
    // // Clear the file at the start of each simulation
    // std::ofstream clear_file(fname, std::ios_base::out);
    // clear_file.close();
    // // Now append output as usual
    // std::ofstream rt_file(fname, std::ios_base::app);
    // rt_file << "Routing table for router " << m_router->get_id() << ", vnet " << vnet << ":\n";
    // for (size_t link = 0; link < m_routing_table[vnet].size(); link++) {
    //     rt_file << "Link " << link << ": Destination=" << dest_router << ", Weight=" << m_weight_table[link] << "\n";
    // }
    // rt_file << "-----------------------------\n";
    // rt_file.close();

    // First find all possible output link candidates
    // For ordered vnet, just choose the first
    // (to make sure different packets don't choose different routes)
    // For unordered vnet, randomly choose any of the links
    // To have a strict ordering between links, they should be given
    // different weights in the topology file

    int output_link = -1;
    std::vector<int> output_link_candidates;
    int num_candidates = 0;

    // Collect all possible next-hop links (any link whose NetDest intersects the message destination)
    for (int link = 0; link < m_routing_table[vnet].size(); link++) {
        if (msg_destination.intersectionIsNotEmpty(m_routing_table[vnet][link])) {
            num_candidates++;
            output_link_candidates.push_back(link);
        }
    }

    if (output_link_candidates.size() == 0) {
        fatal("Fatal Error:: No Route exists from this Router.");
        exit(0);
    }

    // Randomly select any candidate output link
    int candidate = 0;
    if (!(m_router->get_net_ptr())->isVNetOrdered(vnet))
        candidate = rand() % num_candidates;

    output_link = output_link_candidates.at(candidate);

    //panic("%s Routing table executed", __FUNCTION__);

    std::cout << "Output Link selected: " << output_link <<"\n";
    return output_link;
}


void
RoutingUnit::addInDirection(PortDirection inport_dirn, int inport_idx)
{
    m_inports_dirn2idx[inport_dirn] = inport_idx;
    m_inports_idx2dirn[inport_idx]  = inport_dirn;
}

void
RoutingUnit::addOutDirection(PortDirection outport_dirn, int outport_idx)
{
    m_outports_dirn2idx[outport_dirn] = outport_idx;
    m_outports_idx2dirn[outport_idx]  = outport_dirn;
}

// outportCompute() is called by the InputUnit
// It calls the routing table by default.
// A template for adaptive topology-specific routing algorithm
// implementations using port directions rather than a static routing
// table is provided here.

int
RoutingUnit::outportCompute(RouteInfo route, int inport,
                            PortDirection inport_dirn)
{
    int outport = -1;
    g_dest_router = route.dest_router;
    current_router = m_router->get_id();
    std::cout << "Dest_router: " << route.dest_router <<"\n";
    std::cout << "Router ID " << current_router <<"\n";
    // Increment router activity counter

        if (router_activity_counter >= 1000) {
            // Reset counter and trigger stats collection
            router_activity_counter = 0;
            std::cout << "[INFO] Trigger region/global stats collection" << std::endl;
            region_data_collected=1;
        collectRegionStats();
        }
        else{
            //region_data_collected=0;
                router_activity_counter++;
        }
    if (g_memctrl_flag) {
        //writeCollatedMemCtrlStats(route.dest_router, m_router->get_net_ptr()->getActivity(), route.dest_router);
        g_memctrl_flag = false;
        if (!memstats_file_cleared) {
            // Clear the file at the start of each simulation
            FILE *fp = fopen("src/mem/collated_memctrl_stats.txt", "w");
            if (fp) {
                fclose(fp);
            }
            memstats_file_cleared = true;
        }
        FILE *fp = fopen("src/mem/collated_memctrl_stats.txt", "a");
        if (fp) {
            fprintf(fp, "%d %.2f\n", g_dest_router, activity);
            fclose(fp);
        }
    }

    if (route.dest_router == m_router->get_id()) {
        // Multiple NIs may be connected to this router,
        // all with output port direction = "Local"
        // Get exact outport id from table
        outport = lookupRoutingTable(route.vnet, route.net_dest, route.dest_router);
        //std::cout << "[RoutingUnit] Routing: TABLE_ (default)\n";
        return outport;
    }

    // Routing Algorithm set in GarnetNetwork.py
    // Can be over-ridden from command line using --routing-algorithm = 1
    RoutingAlgorithm routing_algorithm =
        (RoutingAlgorithm) m_router->get_net_ptr()->getRoutingAlgorithm();

    switch (routing_algorithm) {
        case TABLE_:
            //std::cout << "[RoutingUnit] Routing: TABLE_\n";
            outport = lookupRoutingTable(route.vnet, route.net_dest, route.dest_router); break;
        case XY_:
            //std::cout << "[RoutingUnit] Routing: XY_\n";
            outport = outportComputeXY(route, inport, inport_dirn); break;
        // any custom algorithm
        case CUSTOM_:
            //std::cout << "[RoutingUnit] Routing: CUSTOM_\n";
            //outport = outportComputeCustom(route, inport, inport_dirn); break;
            outport = GWORouting(route.vnet, route.net_dest, route.dest_router); break;
        default:
            std::cout << "[RoutingUnit] Routing: DEFAULT (TABLE_)\n";
            outport = lookupRoutingTable(route.vnet, route.net_dest, route.dest_router); break;
    }

    assert(outport != -1);
    return outport;
}

int
RoutingUnit::GWORouting(int vnet, NetDest msg_destination, int dest_router)
{

    // Assign a fixed QoS type per packet (using dest_router as packet ID proxy)
    int qos_type;
    if (packet_qos_map.count(dest_router) == 0) {
        qos_type = rand() % 2;
        packet_qos_map[dest_router] = qos_type;
    } else {
        qos_type = packet_qos_map[dest_router];
    }
    std::ofstream qos_log("packet_qos_markings.txt", std::ios_base::app);
    qos_log << "PacketID: " << dest_router << " QoS: " << qos_type << std::endl;
    qos_log.close();

    // --- GWO prototype state (function-static) ---
    // Keep cached, converted region-stats map and a refresh counter as
    // function-statics. Per-router params (enabled, update interval, weights)
    // live in the RoutingUnit instance members and are copied into a
    // local GwoParams when invoking the GWO helper below.
    static std::map<int, gem5::ruby::garnet::GwoRegionStats> cached_gwo_region_stats;
    static int gwo_stats_refresh_counter = 0;



    // First find all possible output link candidates
    // For ordered vnet, just choose the first
    // (to make sure different packets don't choose different routes)
    // For unordered vnet, randomly choose any of the links
    // To have a strict ordering between links, they should be given
    // different weights in the topology file

    int output_link = -1;
    std::vector<int> output_link_candidates;
    int num_candidates = 0;

    // Collect all possible next-hop links (any link whose NetDest intersects the message destination)
    for (int link = 0; link < m_routing_table[vnet].size(); link++) {
        if (msg_destination.intersectionIsNotEmpty(m_routing_table[vnet][link])) {
            num_candidates++;
            output_link_candidates.push_back(link);
        }
    }
    //std::cout << "num_candidates=" << num_candidates;

    // --- Unified GWO-style scoring path (optional, per-router) ---
    // If the router has GWO enabled, build candidate infos and consult the
    // RoutingGWO helper which computes normalized alpha/beta/delta, picks
    // per-QoS or combined links, and can adapt weights.
    static std::map<int, gem5::ruby::garnet::GwoRegionStats> cached_gwo_region_stats_custom;
    static int gwo_stats_refresh_counter_custom = 0;

    if (enable_gwo && output_link_candidates.size() > 0) {
        // Build candidate infos
        std::vector<gem5::ruby::garnet::CandidateInfo> candidate_infos;
        candidate_infos.reserve(output_link_candidates.size());
        for (int link : output_link_candidates) {
            gem5::ruby::garnet::CandidateInfo ci;
            ci.link = link;
            int next_router_id = getNextHopRouterFromTopology(m_router->get_id(), link);
            if (next_router_id == -1) {
                MachineID mid = m_routing_table[vnet][link].smallestElement();
                next_router_id = mid.getNum();
            }
            ci.next_router = next_router_id;
            ci.region_id = getRegionForRouter(next_router_id);
            candidate_infos.push_back(ci);
        }

        // Refresh cached region stats when empty/flagged or when interval exceeded
        if (cached_gwo_region_stats_custom.empty() || region_data_collected ||
            gwo_stats_refresh_counter_custom >= gwo_update_interval) {
            auto raw_region_stats = parseRegionStatsFile(
                "src/mem/ruby/network/garnet/file_region_collated_stats.txt");
            cached_gwo_region_stats_custom.clear();
            // If EMA smoothing is enabled, do a two-pass update: first update
            // EMA arrays for all regions present in the parsed stats, then
            // compute normalized EMA-based combined metric and populate the
            // cached map. This yields a stable regional utility value.
#ifdef PROACTIVE_GWO_EMA
            // First pass: update EMA arrays
            for (auto &kv : raw_region_stats) {
                int rid = kv.first;
                double raw_cong = kv.second.congestion;
                double raw_age = kv.second.aging;
                if (region_ema_congestion[rid] == 0.0 && raw_cong != 0.0)
                    region_ema_congestion[rid] = raw_cong;
                else
                    region_ema_congestion[rid] = REGION_EMA_ALPHA * raw_cong + (1.0 - REGION_EMA_ALPHA) * region_ema_congestion[rid];

                if (region_ema_aging[rid] == 0.0 && raw_age != 0.0)
                    region_ema_aging[rid] = raw_age;
                else
                    region_ema_aging[rid] = REGION_EMA_ALPHA * raw_age + (1.0 - REGION_EMA_ALPHA) * region_ema_aging[rid];
            }

            // compute EMA min/max across the regions present
            double min_ema_cong = std::numeric_limits<double>::infinity();
            double max_ema_cong = 0.0;
            double min_ema_age = std::numeric_limits<double>::infinity();
            double max_ema_age = 0.0;
            for (auto &kv : raw_region_stats) {
                int rid = kv.first;
                double ec = region_ema_congestion[rid];
                double ea = region_ema_aging[rid];
                if (ec < min_ema_cong) min_ema_cong = ec;
                if (ec > max_ema_cong) max_ema_cong = ec;
                if (ea < min_ema_age) min_ema_age = ea;
                if (ea > max_ema_age) max_ema_age = ea;
            }

            // second pass: populate cached stats with normalized combined metric
            const double w_cong = 0.6;
            const double w_age = 0.4;
            for (auto &kv : raw_region_stats) {
                gem5::ruby::garnet::GwoRegionStats grs;
                int rid = kv.first;
                grs.congestion = region_ema_congestion[rid];
                grs.aging = region_ema_aging[rid];
                grs.latency = kv.second.latency;
                grs.bandwidth = kv.second.bandwidth;
                // normalize EMA values to 0..1 for combined score
                double cong_norm = 0.5;
                if (max_ema_cong > min_ema_cong) cong_norm = (region_ema_congestion[rid] - min_ema_cong) / (max_ema_cong - min_ema_cong);
                double age_norm = 0.5;
                if (max_ema_age > min_ema_age) age_norm = (region_ema_aging[rid] - min_ema_age) / (max_ema_age - min_ema_age);
                grs.combined = std::max(0.0, std::min(1.0, w_cong * cong_norm + w_age * age_norm));
                cached_gwo_region_stats_custom[kv.first] = grs;
            }
#else
            for (auto &kv : raw_region_stats) {
                gem5::ruby::garnet::GwoRegionStats grs;
                grs.congestion = kv.second.congestion;
                grs.latency = kv.second.latency;
                grs.bandwidth = kv.second.bandwidth;
                grs.aging = kv.second.aging;
                grs.combined = kv.second.combined;
                cached_gwo_region_stats_custom[kv.first] = grs;
            }
#endif
            gwo_stats_refresh_counter = 0;
            region_data_collected = 0;
        } else {
            gwo_stats_refresh_counter_custom++;
        }

        // Local params from per-router members
        gem5::ruby::garnet::GwoParams local_gwo_params;
        local_gwo_params.enabled = enable_gwo;
        local_gwo_params.update_interval = gwo_update_interval;
        local_gwo_params.w_alpha = gwo_w_alpha;
        local_gwo_params.w_beta = gwo_w_beta;
        local_gwo_params.w_delta = gwo_w_delta;

        auto scores = gem5::ruby::garnet::computeCandidateScores(candidate_infos, cached_gwo_region_stats_custom, local_gwo_params);

        // Apply per-router predicted congestion penalty to alpha and beta
        // Assumption: get_predicted_congestion() returns 0..100 (percent).
        // Convert to fraction and scale by the per-router penalty weight.
        double pred_cong_frac = static_cast<double>(get_predicted_congestion()) / 100.0;
        double penalty_weight = m_proactive_penalty_weight; // per-router tunable
        for (auto &cs : scores) {
            double penalty = pred_cong_frac * penalty_weight;
            // subtract penalty and clamp to [0,1]
            cs.alpha_norm = std::max(0.0, std::min(1.0, cs.alpha_norm - penalty));
            cs.beta_norm = std::max(0.0, std::min(1.0, cs.beta_norm - penalty));
        }

        // Check predicted values to optionally trigger Delta routing override
        // Use the per-router predicted values (0..100 / 0..1) and compare
        // against the per-router thresholds. If exceeded, this will prefer
        // the candidate with maximal delta_norm.
        double predicted_cong = static_cast<double>(get_predicted_congestion()); // 0..100
        double predicted_age = get_predicted_aging(); // 0..1

        // If predictions indicate hotspot/aging, optionally boost delta contribution
        bool trigger_delta_boost = (predicted_cong > static_cast<double>(m_proactive_delta_cong_threshold)) |
                                   (predicted_age > m_proactive_delta_age_threshold);
#ifdef PROACTIVE_GWO_EMA
        // Additionally, if EMA model is enabled, allow regional EMA combined
        // utility to trigger delta override. This makes the DELTA route choice
        // responsive to aggregated regional signals even when the per-router
        // predictor is not enabled.
        const double EMA_DELTA_THRESHOLD = 0.7; // 0..1 normalized
        for (const auto &cs : scores) {
            if (cs.region_id != -1 && cached_gwo_region_stats_custom.count(cs.region_id)) {
                const auto &grs = cached_gwo_region_stats_custom.at(cs.region_id);
                if (grs.combined >= EMA_DELTA_THRESHOLD) { trigger_delta_boost = true; break; }
            }
        }
#endif

        if (trigger_delta_boost) {
            double boost = m_proactive_delta_boost;
            for (auto &cs : scores) {
                cs.delta_norm = std::max(0.0, std::min(1.0, cs.delta_norm * boost));
            }
        }

        int chosen_link = -1;
        if (trigger_delta_boost) {
            double best_delta = -1.0;
            for (const auto &cs : scores) {
                if (cs.delta_norm > best_delta) { best_delta = cs.delta_norm; chosen_link = cs.link; }
            }
            if (chosen_link != -1) {
                gem5::ruby::garnet::updateWeightsGWO(local_gwo_params, scores, cached_gwo_region_stats_custom);
                // persist weights
                gwo_w_alpha = local_gwo_params.w_alpha;
                gwo_w_beta = local_gwo_params.w_beta;
                gwo_w_delta = local_gwo_params.w_delta;
                output_link = chosen_link;
                std::cout << "[CustomRouting:GWO] RoutingUsed=DELTA  Link=" << output_link << " (Delta override)" << std::endl;
                return output_link;
            }
        }

        // Per-QoS selection using normalized metrics
        if (qos_type == 0) {
            double best_alpha = -1.0;
            for (const auto &cs : scores) {
                if (cs.alpha_norm > best_alpha) { best_alpha = cs.alpha_norm; chosen_link = cs.link; }
            }
        } else if (qos_type == 1) {
            double best_beta = -1.0;
            for (const auto &cs : scores) {
                if (cs.beta_norm > best_beta) { best_beta = cs.beta_norm; chosen_link = cs.link; }
            }
        } else {
            chosen_link = gem5::ruby::garnet::pickBestLinkFromScores(scores, local_gwo_params, cached_gwo_region_stats_custom);
        }

        if (chosen_link != -1) {
            gem5::ruby::garnet::updateWeightsGWO(local_gwo_params, scores, cached_gwo_region_stats_custom);
            gwo_w_alpha = local_gwo_params.w_alpha;
            gwo_w_beta = local_gwo_params.w_beta;
            gwo_w_delta = local_gwo_params.w_delta;
            output_link = chosen_link;
            if (qos_type == 0) {
                std::cout << "[CustomRouting:GWO] RoutingUsed=ALPHA  Link=" << output_link << std::endl;
            } else if (qos_type == 1) {
                std::cout << "[CustomRouting:GWO] RoutingUsed=BETA   Link=" << output_link << std::endl;
            } else {
                std::cout << "[CustomRouting:GWO] RoutingUsed=COMBINED  Link=" << output_link << std::endl;
            }
            return output_link;
        }
        // else fall back to the existing per-QoS legacy logic below
    }

    // --- Prepare GWO candidate infos and refresh converted region stats ---
    // Build candidate infos from output_link_candidates so the GWO module can
    // consume them later. We also lazily refresh the cached GwoRegionStats
    // by converting the file-parsed RegionStats into the module's type.
    std::vector<gem5::ruby::garnet::CandidateInfo> candidate_infos;
    candidate_infos.reserve(output_link_candidates.size());
    for (int link : output_link_candidates) {
        gem5::ruby::garnet::CandidateInfo ci;
        ci.link = link;
        int next_router_id = getNextHopRouterFromTopology(m_router->get_id(), link);
        if (next_router_id == -1) {
            MachineID mid = m_routing_table[vnet][link].smallestElement();
            next_router_id = mid.getNum();
        }
        ci.next_router = next_router_id;
        ci.region_id = getRegionForRouter(next_router_id);
        candidate_infos.push_back(ci);
    }

    // Refresh converted region stats if needed (on first use, when flagged by
    // region_data_collected, or when refresh counter exceeds interval).
    if (cached_gwo_region_stats.empty() || region_data_collected ||
        gwo_stats_refresh_counter >= gwo_update_interval) {
        auto raw_region_stats = parseRegionStatsFile(
            "src/mem/ruby/network/garnet/file_region_collated_stats.txt");
        cached_gwo_region_stats.clear();
        // If EMA smoothing is enabled, update EMAs for all regions first,
        // then compute a normalized combined utility and populate the cache.
#ifdef PROACTIVE_GWO_EMA
        for (auto &kv : raw_region_stats) {
            int rid = kv.first;
            double raw_cong = kv.second.congestion;
            double raw_age = kv.second.aging;
            if (region_ema_congestion[rid] == 0.0 && raw_cong != 0.0)
                region_ema_congestion[rid] = raw_cong;
            else
                region_ema_congestion[rid] = REGION_EMA_ALPHA * raw_cong + (1.0 - REGION_EMA_ALPHA) * region_ema_congestion[rid];

            if (region_ema_aging[rid] == 0.0 && raw_age != 0.0)
                region_ema_aging[rid] = raw_age;
            else
                region_ema_aging[rid] = REGION_EMA_ALPHA * raw_age + (1.0 - REGION_EMA_ALPHA) * region_ema_aging[rid];
        }

        double min_ema_cong = std::numeric_limits<double>::infinity();
        double max_ema_cong = 0.0;
        double min_ema_age = std::numeric_limits<double>::infinity();
        double max_ema_age = 0.0;
        for (auto &kv : raw_region_stats) {
            int rid = kv.first;
            double ec = region_ema_congestion[rid];
            double ea = region_ema_aging[rid];
            if (ec < min_ema_cong) min_ema_cong = ec;
            if (ec > max_ema_cong) max_ema_cong = ec;
            if (ea < min_ema_age) min_ema_age = ea;
            if (ea > max_ema_age) max_ema_age = ea;
        }

        const double w_cong = 0.6;
        const double w_age = 0.4;
        for (auto &kv : raw_region_stats) {
            gem5::ruby::garnet::GwoRegionStats grs;
            int rid = kv.first;
            grs.congestion = region_ema_congestion[rid];
            grs.aging = region_ema_aging[rid];
            grs.latency = kv.second.latency;
            grs.bandwidth = kv.second.bandwidth;
            double cong_norm = 0.5;
            if (max_ema_cong > min_ema_cong) cong_norm = (region_ema_congestion[rid] - min_ema_cong) / (max_ema_cong - min_ema_cong);
            double age_norm = 0.5;
            if (max_ema_age > min_ema_age) age_norm = (region_ema_aging[rid] - min_ema_age) / (max_ema_age - min_ema_age);
            grs.combined = std::max(0.0, std::min(1.0, w_cong * cong_norm + w_age * age_norm));
            cached_gwo_region_stats[kv.first] = grs;
        }
#else
        for (auto &kv : raw_region_stats) {
            gem5::ruby::garnet::GwoRegionStats grs;
            grs.congestion = kv.second.congestion;
            grs.latency = kv.second.latency;
            grs.bandwidth = kv.second.bandwidth;
            grs.aging = kv.second.aging;
            grs.combined = kv.second.combined;
            cached_gwo_region_stats[kv.first] = grs;
        }
#endif
        gwo_stats_refresh_counter = 0;
        region_data_collected = 0;
    } else {
        gwo_stats_refresh_counter++;
    }

    // --- Use GWO module advisory selection if enabled ---
    if (enable_gwo && !candidate_infos.empty()) {
        // Build a local params object from this router's configured fields so
        // the GWO helper has access to weights and update interval. We will
        // write back any weight updates after calling the updater.
        gem5::ruby::garnet::GwoParams local_gwo_params;
        local_gwo_params.enabled = enable_gwo;
        local_gwo_params.update_interval = gwo_update_interval;
        local_gwo_params.w_alpha = gwo_w_alpha;
        local_gwo_params.w_beta = gwo_w_beta;
        local_gwo_params.w_delta = gwo_w_delta;

        auto scores = gem5::ruby::garnet::computeCandidateScores(candidate_infos, cached_gwo_region_stats, local_gwo_params);

        // Apply per-router predicted congestion penalty to alpha and beta
        // Use the current router's predictor output (per-decision). See notes above.
        double pred_cong_frac = static_cast<double>(get_predicted_congestion()) / 100.0;
        double penalty_weight = m_proactive_penalty_weight; // per-router tunable
        for (auto &cs : scores) {
            double penalty = pred_cong_frac * penalty_weight;
            cs.alpha_norm = std::max(0.0, std::min(1.0, cs.alpha_norm - penalty));
            cs.beta_norm = std::max(0.0, std::min(1.0, cs.beta_norm - penalty));
        }

        // Check for high congestion/aging to trigger Delta routing override
        double peak_cong = 0.0;
        double peak_age = 0.0;
        for (const auto &ci : candidate_infos) {
            double predicted_cong = get_predicted_congestion();
            double predicted_age = get_predicted_aging();
            if (predicted_cong > peak_cong) peak_cong = predicted_cong;
            if (predicted_age > peak_age) peak_age = predicted_age;
        }

    int chosen_link = -1;
        // If predicted congestion or aging is sufficiently high, choose Delta-best (avoid congestion/aging)
        bool ema_trigger = false;
#ifdef PROACTIVE_GWO_EMA
        const double EMA_DELTA_THRESHOLD = 0.7; // 0..1 normalized
        for (const auto &ci : candidate_infos) {
            if (ci.region_id != -1 && cached_gwo_region_stats.count(ci.region_id)) {
                const auto &grs = cached_gwo_region_stats.at(ci.region_id);
                if (grs.combined >= EMA_DELTA_THRESHOLD) { ema_trigger = true; break; }
            }
        }
#endif
        if (static_cast<double>(get_predicted_congestion()) > static_cast<double>(m_proactive_delta_cong_threshold) ||
            get_predicted_aging() > m_proactive_delta_age_threshold || ema_trigger) {
            double best_delta = -1.0;
            for (const auto &cs : scores) {
                if (cs.delta_norm > best_delta) { best_delta = cs.delta_norm; chosen_link = cs.link; }
            }
            if (chosen_link != -1) {
                gem5::ruby::garnet::updateWeightsGWO(local_gwo_params, scores, cached_gwo_region_stats);
                // write back adapted weights to per-router members
                gwo_w_alpha = local_gwo_params.w_alpha;
                gwo_w_beta = local_gwo_params.w_beta;
                gwo_w_delta = local_gwo_params.w_delta;
                output_link = chosen_link;
                std::cout << "[GWORouting] RoutingUsed=DELTA  Link=" << output_link << " (Delta override due to high cong/age)" << std::endl;
                return output_link;
            }
        }

        // Otherwise pick per-QoS best: qos 0 -> highest alpha, qos 1 -> highest beta
        if (qos_type == 0) {
            double best_alpha = -1.0;
            for (const auto &cs : scores) {
                if (cs.alpha_norm > best_alpha) { best_alpha = cs.alpha_norm; chosen_link = cs.link; }
            }
        } else if (qos_type == 1) {
            double best_beta = -1.0;
            for (const auto &cs : scores) {
                if (cs.beta_norm > best_beta) { best_beta = cs.beta_norm; chosen_link = cs.link; }
            }
        } else {
            chosen_link = gem5::ruby::garnet::pickBestLinkFromScores(scores, local_gwo_params, cached_gwo_region_stats);
        }

        if (chosen_link != -1) {
            gem5::ruby::garnet::updateWeightsGWO(local_gwo_params, scores, cached_gwo_region_stats);
            // persist updated weights back to the router instance
            gwo_w_alpha = local_gwo_params.w_alpha;
            gwo_w_beta = local_gwo_params.w_beta;
            gwo_w_delta = local_gwo_params.w_delta;
            output_link = chosen_link;
            if (qos_type == 0) {
                std::cout << "[GWORouting] RoutingUsed=ALPHA  Link=" << output_link << " (latency-sensitive)" << std::endl;
            } else if (qos_type == 1) {
                std::cout << "[GWORouting] RoutingUsed=BETA   Link=" << output_link << " (bandwidth-sensitive)" << std::endl;
            } else {
                std::cout << "[GWORouting] RoutingUsed=COMBINED  Link=" << output_link << std::endl;
            }
            return output_link;
        }
        // else fall through to existing QoS-specific logic
    }

    // Only apply Alpha scoring when the packet is latency-sensitive (qos_type == 0)
    if (qos_type == 0) {
        // Compute alpha (latency + congestion) for each candidate output link and pick best
        std::map<int, RegionStats> region_stats = parseRegionStatsFile(
            "src/mem/ruby/network/garnet/file_region_collated_stats.txt");

        int best_link = -1;
        double best_alpha = std::numeric_limits<double>::max();

        // First collect raw alpha values for all candidates, and track cong/age
        struct LinkStats { int link; double alpha; double cong; double age; };
        std::vector<LinkStats> link_stats;
        double max_cong = 0.0;
        double max_age = 0.0;
        for (int link : output_link_candidates) {
            int next_router_id = getNextHopRouterFromTopology(m_router->get_id(), link);
            if (next_router_id == -1) {
                MachineID mid = m_routing_table[vnet][link].smallestElement();
                next_router_id = mid.getNum();
            }
            int region_id = getRegionForRouter(next_router_id);
            double alpha = std::numeric_limits<double>::max() / 4;
            double cong = 0.0;
            double age = 0.0;
            if (region_id != -1 && region_stats.count(region_id)) {
                RegionStats rs = region_stats.at(region_id);
                alpha = rs.congestion + rs.latency;
                cong = rs.congestion;
                age = rs.aging;
            }
            link_stats.push_back({link, alpha, cong, age});
            if (cong > max_cong) max_cong = cong;
            if (age > max_age) max_age = age;
        }

        // Print all raw alpha values in one line for easy inspection
        // std::cout << "Candidate raw alphas: ";
        // for (auto &p : link_alphas) {
        //     std::cout << "(link=" << p.first << ", alpha=" << p.second << ") ";
        // }
        // std::cout << std::endl;

        // Find min and max alpha among valid entries
        double min_alpha = std::numeric_limits<double>::max();
        double max_alpha = 0.0;
        for (auto &p : link_stats) {
            double a = p.alpha;
            if (a < min_alpha) min_alpha = a;
            if (a > max_alpha) max_alpha = a;
        }

        // Normalize into range [1,10] and pick best (smallest normalized alpha)
        for (auto &p : link_stats) {
            int link = p.link;
            double alpha = p.alpha;
            double norm_alpha;
            if (min_alpha == std::numeric_limits<double>::max()) {
                // No valid alphas parsed; fallback
                norm_alpha = 10.0;
            } else if (max_alpha == min_alpha) {
                // all equal -> middle value
                norm_alpha = 5.5;
            } else {
                // map [min_alpha, max_alpha] -> [1,10]
                norm_alpha = 1.0 + (alpha - min_alpha) * 9.0 / (max_alpha - min_alpha);
            }

            // For logging, also compute router/region again (prefer topology mapping)
            int next_router_id = getNextHopRouterFromTopology(m_router->get_id(), link);
            if (next_router_id == -1) {
                MachineID mid = m_routing_table[vnet][link].smallestElement();
                next_router_id = mid.getNum();
            }
            int region_id = getRegionForRouter(next_router_id);

            //std::cout << "Link " << link << " -> router " << next_router_id << " alpha=" << norm_alpha << std::endl;

            if (norm_alpha < best_alpha) {
                best_alpha = norm_alpha;
                best_link = link;
            }
        }
        // Decide whether to override with Delta routing when congestion or aging is high
        if (best_link != -1) {
            output_link = best_link;
            if (static_cast<double>(get_predicted_congestion()) > static_cast<double>(m_proactive_delta_cong_threshold) ||
                get_predicted_aging() > m_proactive_delta_age_threshold) {
                // build tuple list for delta helper
                std::vector<std::tuple<int,double,double>> tuples;
                for (auto &s : link_stats) tuples.emplace_back(s.link, s.cong, s.age);
                int delta_link = pickDeltaFromLinkVals(tuples);
                if (delta_link != -1) {
                    std::cout << "[OVERRIDE] Delta routing chosen over Alpha due to high congestion/aging.\n";
                    output_link = delta_link;
                }
            }
        } else {
            if (output_link_candidates.size() == 0) {
                fatal("Fatal Error:: No Route exists from this Router.");
                exit(0);
            }
            // Randomly select any candidate output link for unordered vnets, otherwise take first
            int candidate = 0;
            if (!(m_router->get_net_ptr())->isVNetOrdered(vnet))
                candidate = rand() % num_candidates;
            output_link = output_link_candidates.at(candidate);
        }
    } else if (qos_type == 1) {
        // Beta routing for bandwidth-sensitive packets: score = bandwidth / (aging + eps)
        std::map<int, RegionStats> region_stats = parseRegionStatsFile(
            "src/mem/ruby/network/garnet/file_region_collated_stats.txt");

        int best_beta_link = -1;
        double best_beta = -1.0;
        const double eps = 1e-6;
        struct BetaStats { int link; double beta; double cong; double age; };
        std::vector<BetaStats> beta_stats;
        double max_cong = 0.0;
        double max_age = 0.0;
        for (int link : output_link_candidates) {
            int next_router_id = getNextHopRouterFromTopology(m_router->get_id(), link);
            if (next_router_id == -1) {
                MachineID mid = m_routing_table[vnet][link].smallestElement();
                next_router_id = mid.getNum();
            }
            int region_id = getRegionForRouter(next_router_id);
            double beta = -1.0;
            double cong = 0.0;
            double age = 0.0;
            if (region_id != -1 && region_stats.count(region_id)) {
                RegionStats rs = region_stats.at(region_id);
                // Use Utility_bw if available; if zero, fallback to Utility_combined
                double eff_bw = rs.bandwidth;
                if (eff_bw <= eps && rs.combined > eps) {
                    eff_bw = rs.combined;
                }
                // Last-resort fallback: small function of latency to avoid zero numerator
                if (eff_bw <= eps) {
                    eff_bw = rs.latency * 1e-3; // scale down latency (Utility_lat) as tiny proxy
                }
                beta = eff_bw / (rs.aging + eps);
                cong = rs.congestion;
                age = rs.aging;
            }
            beta_stats.push_back({link, beta, cong, age});
            if (cong > max_cong) max_cong = cong;
            if (age > max_age) max_age = age;
        }

        // Log all beta scores
        //std::cout << "Candidate beta scores: ";
        //for (auto &p : beta_stats) {
            //std::cout << "(link=" << p.link << ", beta=" << p.beta << ") ";
        //}
        //std::cout << std::endl;

        for (auto &p : beta_stats) {
            int link = p.link;
            double beta = p.beta;
            if (beta > best_beta) {
                best_beta = beta;
                best_beta_link = link;
            }
            // log per-link beta
            int next_router_id = getNextHopRouterFromTopology(m_router->get_id(), link);
            if (next_router_id == -1) {
                MachineID mid = m_routing_table[vnet][link].smallestElement();
                next_router_id = mid.getNum();
            }
            int region_id = getRegionForRouter(next_router_id);
            // std::cout << "Link " << link << " -> router " << next_router_id
            //           << " region " << region_id << " beta=" << beta << std::endl;
        }

            if (best_beta_link != -1) {
            output_link = best_beta_link;
            if (static_cast<double>(get_predicted_congestion()) > static_cast<double>(m_proactive_delta_cong_threshold) ||
                get_predicted_aging() > m_proactive_delta_age_threshold) {
                std::vector<std::tuple<int,double,double>> tuples;
                for (auto &b : beta_stats) tuples.emplace_back(b.link, b.cong, b.age);
                int delta_link = pickDeltaFromLinkVals(tuples);
                if (delta_link != -1) {
                    std::cout << "[OVERRIDE] Delta routing chosen over Beta due to high congestion/aging.\n";
                    output_link = delta_link;
                }
            }
        } else {
            // fallback selection
            if (output_link_candidates.size() == 0) {
                fatal("Fatal Error:: No Route exists from this Router.");
                exit(0);
            }
            int candidate = 0;
            if (!(m_router->get_net_ptr())->isVNetOrdered(vnet))
                candidate = rand() % num_candidates;
            output_link = output_link_candidates.at(candidate);
        }
    } else if (qos_type == 2) {
        // Delta routing for balanced aging/congestion (lower is better)
        std::map<int, RegionStats> region_stats = parseRegionStatsFile(
            "src/mem/ruby/network/garnet/file_region_collated_stats.txt");

        struct LinkVals { int link; double cong; double age; };
        std::vector<LinkVals> link_vals;

        double min_cong = std::numeric_limits<double>::max();
        double max_cong = 0.0;
        double min_age = std::numeric_limits<double>::max();
        double max_age = 0.0;

        for (int link : output_link_candidates) {
            int next_router_id = getNextHopRouterFromTopology(m_router->get_id(), link);
            if (next_router_id == -1) {
                MachineID mid = m_routing_table[vnet][link].smallestElement();
                next_router_id = mid.getNum();
            }
            int region_id = getRegionForRouter(next_router_id);
            double cong = std::numeric_limits<double>::max() / 4;
            double age = std::numeric_limits<double>::max() / 4;
            if (region_id != -1 && region_stats.count(region_id)) {
                RegionStats rs = region_stats[region_id];
                cong = rs.congestion;
                age = rs.aging;
            }
            link_vals.push_back({link, cong, age});
            if (cong < min_cong) min_cong = cong;
            if (cong > max_cong) max_cong = cong;
            if (age < min_age) min_age = age;
            if (age > max_age) max_age = age;
        }

        // Log raw delta inputs
        // std::cout << "Candidate raw deltas (congestion, aging): ";
        // for (auto &lv : link_vals) {
        //     std::cout << "(link=" << lv.link << ", cong=" << lv.cong << ", age=" << lv.age << ") ";
        // }
        // std::cout << std::endl;

        // Normalize each metric into [1,10] and combine with weights
        const double w_cong = 0.5;
        const double w_age = 0.5;

        int best_delta_link = -1;
        double best_delta_score = std::numeric_limits<double>::max();

        for (auto &lv : link_vals) {
            double norm_cong;
            if (min_cong == std::numeric_limits<double>::max()) {
                norm_cong = 10.0;
            } else if (max_cong == min_cong) {
                norm_cong = 5.5;
            } else {
                norm_cong = 1.0 + (lv.cong - min_cong) * 9.0 / (max_cong - min_cong);
            }

            double norm_age;
            if (min_age == std::numeric_limits<double>::max()) {
                norm_age = 10.0;
            } else if (max_age == min_age) {
                norm_age = 5.5;
            } else {
                norm_age = 1.0 + (lv.age - min_age) * 9.0 / (max_age - min_age);
            }

            double delta_score = w_cong * norm_cong + w_age * norm_age;

            // For logging, determine next_router and region
            int next_router_id = getNextHopRouterFromTopology(m_router->get_id(), lv.link);
            if (next_router_id == -1) {
                MachineID mid = m_routing_table[vnet][lv.link].smallestElement();
                next_router_id = mid.getNum();
            }
            int region_id = getRegionForRouter(next_router_id);

            // std::cout << "Link " << lv.link << " -> router " << next_router_id
            //           << " region " << region_id << " cong=" << lv.cong
            //           << " norm_cong=" << norm_cong << " age=" << lv.age
            //           << " norm_age=" << norm_age << " delta_score=" << delta_score << std::endl;

            if (delta_score < best_delta_score) {
                best_delta_score = delta_score;
                best_delta_link = lv.link;
            }
        }

        if (best_delta_link != -1) {
            output_link = best_delta_link;
        } else {
            // fallback selection
            if (output_link_candidates.size() == 0) {
                fatal("Fatal Error:: No Route exists from this Router.");
                exit(0);
            }
            int candidate = 0;
            if (!(m_router->get_net_ptr())->isVNetOrdered(vnet))
                candidate = rand() % num_candidates;
            output_link = output_link_candidates.at(candidate);
        }
    } else {
        // Not latency-sensitive and not bandwidth-sensitive: use default candidate selection
        if (output_link_candidates.size() == 0) {
            fatal("Fatal Error:: No Route exists from this Router.");
            exit(0);
        }
        int candidate = 0;
        if (!(m_router->get_net_ptr())->isVNetOrdered(vnet))
            candidate = rand() % num_candidates;
        output_link = output_link_candidates.at(candidate);
    }

    //panic("%s Routing table executed", __FUNCTION__);

    std::cout << "Output Link selected: " << output_link <<"\n";
    return output_link;
}


int
RoutingUnit::CustomRouting(int vnet, NetDest msg_destination, int dest_router)
{

    // Assign a fixed QoS type per packet (using dest_router as packet ID proxy)
    int qos_type;
    if (packet_qos_map.count(dest_router) == 0) {
        qos_type = rand() % 2;
        packet_qos_map[dest_router] = qos_type;
    } else {
        qos_type = packet_qos_map[dest_router];
    }
    std::ofstream qos_log("packet_qos_markings.txt", std::ios_base::app);
    qos_log << "PacketID: " << dest_router << " QoS: " << qos_type << std::endl;
    qos_log.close();



    // // Print the routing table for this vnet to a file
    // std::ofstream rt_file;
    // std::string fname = "routing_table_router" + std::to_string(m_router->get_id()) + "_vnet" + std::to_string(vnet) + ".txt";
    // rt_file.open(fname, std::ios_base::app);
    // rt_file << "Routing table for router " << m_router->get_id() << ", vnet " << vnet << ":\n";
    // // Use dest_router as the destination for each link
    // for (size_t link = 0; link < m_routing_table[vnet].size(); link++) {
    //     rt_file << "Link " << link << ": Destination=" << dest_router << ", Weight=" << m_weight_table[link] << "\n";
    // }
    // rt_file << "-----------------------------\n";
    // rt_file.close();

    // First find all possible output link candidates
    // For ordered vnet, just choose the first
    // (to make sure different packets don't choose different routes)
    // For unordered vnet, randomly choose any of the links
    // To have a strict ordering between links, they should be given
    // different weights in the topology file

    int output_link = -1;
    std::vector<int> output_link_candidates;
    int num_candidates = 0;

    // Collect all possible next-hop links (any link whose NetDest intersects the message destination)
    for (int link = 0; link < m_routing_table[vnet].size(); link++) {
        if (msg_destination.intersectionIsNotEmpty(m_routing_table[vnet][link])) {
            num_candidates++;
            output_link_candidates.push_back(link);
        }
    }
    //std::cout << "num_candidates=" << num_candidates;

    // Only apply Alpha scoring when the packet is latency-sensitive (qos_type == 0)
    if (qos_type == 0) {
        // Compute alpha (latency + congestion) for each candidate output link and pick best
        std::map<int, RegionStats> region_stats = parseRegionStatsFile(
            "src/mem/ruby/network/garnet/file_region_collated_stats.txt");

        int best_link = -1;
        double best_alpha = std::numeric_limits<double>::max();

        // First collect raw alpha values for all candidates, and track cong/age
        struct LinkStats { int link; double alpha; double cong; double age; };
        std::vector<LinkStats> link_stats;
        double max_cong = 0.0;
        double max_age = 0.0;
        for (int link : output_link_candidates) {
            int next_router_id = getNextHopRouterFromTopology(m_router->get_id(), link);
            if (next_router_id == -1) {
                MachineID mid = m_routing_table[vnet][link].smallestElement();
                next_router_id = mid.getNum();
            }
            int region_id = getRegionForRouter(next_router_id);
            double alpha = std::numeric_limits<double>::max() / 4;
            double cong = 0.0;
            double age = 0.0;
            if (region_id != -1 && region_stats.count(region_id)) {
                RegionStats rs = region_stats.at(region_id);
                alpha = rs.congestion + rs.latency;
                cong = rs.congestion;
                age = rs.aging;
            }
            link_stats.push_back({link, alpha, cong, age});
            if (cong > max_cong) max_cong = cong;
            if (age > max_age) max_age = age;
        }

        // Print all raw alpha values in one line for easy inspection
        // std::cout << "Candidate raw alphas: ";
        // for (auto &p : link_alphas) {
        //     std::cout << "(link=" << p.first << ", alpha=" << p.second << ") ";
        // }
        // std::cout << std::endl;

        // Find min and max alpha among valid entries
        double min_alpha = std::numeric_limits<double>::max();
        double max_alpha = 0.0;
        for (auto &p : link_stats) {
            double a = p.alpha;
            if (a < min_alpha) min_alpha = a;
            if (a > max_alpha) max_alpha = a;
        }

        // Normalize into range [1,10] and pick best (smallest normalized alpha)
        for (auto &p : link_stats) {
            int link = p.link;
            double alpha = p.alpha;
            double norm_alpha;
            if (min_alpha == std::numeric_limits<double>::max()) {
                // No valid alphas parsed; fallback
                norm_alpha = 10.0;
            } else if (max_alpha == min_alpha) {
                // all equal -> middle value
                norm_alpha = 5.5;
            } else {
                // map [min_alpha, max_alpha] -> [1,10]
                norm_alpha = 1.0 + (alpha - min_alpha) * 9.0 / (max_alpha - min_alpha);
            }

            // For logging, also compute router/region again (prefer topology mapping)
            int next_router_id = getNextHopRouterFromTopology(m_router->get_id(), link);
            if (next_router_id == -1) {
                MachineID mid = m_routing_table[vnet][link].smallestElement();
                next_router_id = mid.getNum();
            }
            int region_id = getRegionForRouter(next_router_id);

            //std::cout << "Link " << link << " -> router " << next_router_id << " alpha=" << norm_alpha << std::endl;

            if (norm_alpha < best_alpha) {
                best_alpha = norm_alpha;
                best_link = link;
            }
        }
        // Decide whether to override with Delta routing when congestion or aging is high
        if (best_link != -1) {
            output_link = best_link;
            if (static_cast<double>(get_predicted_congestion()) > static_cast<double>(m_proactive_delta_cong_threshold) ||
                get_predicted_aging() > m_proactive_delta_age_threshold) {
                // build tuple list for delta helper
                std::vector<std::tuple<int,double,double>> tuples;
                for (auto &s : link_stats) tuples.emplace_back(s.link, s.cong, s.age);
                int delta_link = pickDeltaFromLinkVals(tuples);
                if (delta_link != -1) {
                    std::cout << "[OVERRIDE] Delta routing chosen over Alpha due to high congestion/aging.\n";
                    output_link = delta_link;
                }
            }
        } else {
            if (output_link_candidates.size() == 0) {
                fatal("Fatal Error:: No Route exists from this Router.");
                exit(0);
            }
            // Randomly select any candidate output link for unordered vnets, otherwise take first
            int candidate = 0;
            if (!(m_router->get_net_ptr())->isVNetOrdered(vnet))
                candidate = rand() % num_candidates;
            output_link = output_link_candidates.at(candidate);
        }
    } else if (qos_type == 1) {
        // Beta routing for bandwidth-sensitive packets: score = bandwidth / (aging + eps)
        std::map<int, RegionStats> region_stats = parseRegionStatsFile(
            "src/mem/ruby/network/garnet/file_region_collated_stats.txt");

        int best_beta_link = -1;
        double best_beta = -1.0;
        const double eps = 1e-6;
        struct BetaStats { int link; double beta; double cong; double age; };
        std::vector<BetaStats> beta_stats;
        double max_cong = 0.0;
        double max_age = 0.0;
        for (int link : output_link_candidates) {
            int next_router_id = getNextHopRouterFromTopology(m_router->get_id(), link);
            if (next_router_id == -1) {
                MachineID mid = m_routing_table[vnet][link].smallestElement();
                next_router_id = mid.getNum();
            }
            int region_id = getRegionForRouter(next_router_id);
            double beta = -1.0;
            double cong = 0.0;
            double age = 0.0;
            if (region_id != -1 && region_stats.count(region_id)) {
                RegionStats rs = region_stats.at(region_id);
                // Use Utility_bw if available; if zero, fallback to Utility_combined
                double eff_bw = rs.bandwidth;
                if (eff_bw <= eps && rs.combined > eps) {
                    eff_bw = rs.combined;
                }
                // Last-resort fallback: small function of latency to avoid zero numerator
                if (eff_bw <= eps) {
                    eff_bw = rs.latency * 1e-3; // scale down latency (Utility_lat) as tiny proxy
                }
                beta = eff_bw / (rs.aging + eps);
                cong = rs.congestion;
                age = rs.aging;
            }
            beta_stats.push_back({link, beta, cong, age});
            if (cong > max_cong) max_cong = cong;
            if (age > max_age) max_age = age;
        }

        // Log all beta scores
        //std::cout << "Candidate beta scores: ";
        //for (auto &p : beta_stats) {
            //std::cout << "(link=" << p.link << ", beta=" << p.beta << ") ";
        //}
        //std::cout << std::endl;

        for (auto &p : beta_stats) {
            int link = p.link;
            double beta = p.beta;
            if (beta > best_beta) {
                best_beta = beta;
                best_beta_link = link;
            }
            // log per-link beta
            int next_router_id = getNextHopRouterFromTopology(m_router->get_id(), link);
            if (next_router_id == -1) {
                MachineID mid = m_routing_table[vnet][link].smallestElement();
                next_router_id = mid.getNum();
            }
            int region_id = getRegionForRouter(next_router_id);
            // std::cout << "Link " << link << " -> router " << next_router_id
            //           << " region " << region_id << " beta=" << beta << std::endl;
        }

            if (best_beta_link != -1) {
            output_link = best_beta_link;
            if (static_cast<double>(get_predicted_congestion()) > static_cast<double>(m_proactive_delta_cong_threshold) ||
                get_predicted_aging() > m_proactive_delta_age_threshold) {
                std::vector<std::tuple<int,double,double>> tuples;
                for (auto &b : beta_stats) tuples.emplace_back(b.link, b.cong, b.age);
                int delta_link = pickDeltaFromLinkVals(tuples);
                if (delta_link != -1) {
                    std::cout << "[OVERRIDE] Delta routing chosen over Beta due to high congestion/aging.\n";
                    output_link = delta_link;
                }
            }
        } else {
            // fallback selection
            if (output_link_candidates.size() == 0) {
                fatal("Fatal Error:: No Route exists from this Router.");
                exit(0);
            }
            int candidate = 0;
            if (!(m_router->get_net_ptr())->isVNetOrdered(vnet))
                candidate = rand() % num_candidates;
            output_link = output_link_candidates.at(candidate);
        }
    } else if (qos_type == 2) {
        // Delta routing for balanced aging/congestion (lower is better)
        std::map<int, RegionStats> region_stats = parseRegionStatsFile(
            "src/mem/ruby/network/garnet/file_region_collated_stats.txt");

        struct LinkVals { int link; double cong; double age; };
        std::vector<LinkVals> link_vals;

        double min_cong = std::numeric_limits<double>::max();
        double max_cong = 0.0;
        double min_age = std::numeric_limits<double>::max();
        double max_age = 0.0;

        for (int link : output_link_candidates) {
            int next_router_id = getNextHopRouterFromTopology(m_router->get_id(), link);
            if (next_router_id == -1) {
                MachineID mid = m_routing_table[vnet][link].smallestElement();
                next_router_id = mid.getNum();
            }
            int region_id = getRegionForRouter(next_router_id);
            double cong = std::numeric_limits<double>::max() / 4;
            double age = std::numeric_limits<double>::max() / 4;
            if (region_id != -1 && region_stats.count(region_id)) {
                RegionStats rs = region_stats[region_id];
                cong = rs.congestion;
                age = rs.aging;
            }
            link_vals.push_back({link, cong, age});
            if (cong < min_cong) min_cong = cong;
            if (cong > max_cong) max_cong = cong;
            if (age < min_age) min_age = age;
            if (age > max_age) max_age = age;
        }

        // Log raw delta inputs
        // std::cout << "Candidate raw deltas (congestion, aging): ";
        // for (auto &lv : link_vals) {
        //     std::cout << "(link=" << lv.link << ", cong=" << lv.cong << ", age=" << lv.age << ") ";
        // }
        // std::cout << std::endl;

        // Normalize each metric into [1,10] and combine with weights
        const double w_cong = 0.5;
        const double w_age = 0.5;

        int best_delta_link = -1;
        double best_delta_score = std::numeric_limits<double>::max();

        for (auto &lv : link_vals) {
            double norm_cong;
            if (min_cong == std::numeric_limits<double>::max()) {
                norm_cong = 10.0;
            } else if (max_cong == min_cong) {
                norm_cong = 5.5;
            } else {
                norm_cong = 1.0 + (lv.cong - min_cong) * 9.0 / (max_cong - min_cong);
            }

            double norm_age;
            if (min_age == std::numeric_limits<double>::max()) {
                norm_age = 10.0;
            } else if (max_age == min_age) {
                norm_age = 5.5;
            } else {
                norm_age = 1.0 + (lv.age - min_age) * 9.0 / (max_age - min_age);
            }

            double delta_score = w_cong * norm_cong + w_age * norm_age;

            // For logging, determine next_router and region
            int next_router_id = getNextHopRouterFromTopology(m_router->get_id(), lv.link);
            if (next_router_id == -1) {
                MachineID mid = m_routing_table[vnet][lv.link].smallestElement();
                next_router_id = mid.getNum();
            }
            int region_id = getRegionForRouter(next_router_id);

            // std::cout << "Link " << lv.link << " -> router " << next_router_id
            //           << " region " << region_id << " cong=" << lv.cong
            //           << " norm_cong=" << norm_cong << " age=" << lv.age
            //           << " norm_age=" << norm_age << " delta_score=" << delta_score << std::endl;

            if (delta_score < best_delta_score) {
                best_delta_score = delta_score;
                best_delta_link = lv.link;
            }
        }

        if (best_delta_link != -1) {
            output_link = best_delta_link;
        } else {
            // fallback selection
            if (output_link_candidates.size() == 0) {
                fatal("Fatal Error:: No Route exists from this Router.");
                exit(0);
            }
            int candidate = 0;
            if (!(m_router->get_net_ptr())->isVNetOrdered(vnet))
                candidate = rand() % num_candidates;
            output_link = output_link_candidates.at(candidate);
        }
    } else {
        // Not latency-sensitive and not bandwidth-sensitive: use default candidate selection
        if (output_link_candidates.size() == 0) {
            fatal("Fatal Error:: No Route exists from this Router.");
            exit(0);
        }
        int candidate = 0;
        if (!(m_router->get_net_ptr())->isVNetOrdered(vnet))
            candidate = rand() % num_candidates;
        output_link = output_link_candidates.at(candidate);
    }

    //panic("%s Routing table executed", __FUNCTION__);

    std::cout << "Output Link selected: " << output_link <<"\n";
    return output_link;
}

// XY routing implemented using port directions
// Only for reference purpose in a Mesh
// By default Garnet uses the routing table
int
RoutingUnit::outportComputeXY(RouteInfo route,
                              int inport,
                              PortDirection inport_dirn)
{
    PortDirection outport_dirn = "Unknown";

    [[maybe_unused]] int num_rows = m_router->get_net_ptr()->getNumRows();
    int num_cols = m_router->get_net_ptr()->getNumCols();
    assert(num_rows > 0 && num_cols > 0);



    int my_id = m_router->get_id();
    int my_x = my_id % num_cols;
    int my_y = my_id / num_cols;

    int dest_id = route.dest_router;
    int dest_x = dest_id % num_cols;
    int dest_y = dest_id / num_cols;

    int x_hops = abs(dest_x - my_x);
    int y_hops = abs(dest_y - my_y);

    bool x_dirn = (dest_x >= my_x);
    bool y_dirn = (dest_y >= my_y);

//panic("%s XY routing executed", __FUNCTION__);

    // already checked that in outportCompute() function
    assert(!(x_hops == 0 && y_hops == 0));

    if (x_hops > 0) {
        if (x_dirn) {
            assert(inport_dirn == "Local" || inport_dirn == "West");
            outport_dirn = "East";
        } else {
            assert(inport_dirn == "Local" || inport_dirn == "East");
            outport_dirn = "West";
        }
    } else if (y_hops > 0) {
        if (y_dirn) {
            // "Local" or "South" or "West" or "East"
            assert(inport_dirn != "North");
            outport_dirn = "North";
        } else {
            // "Local" or "North" or "West" or "East"
            assert(inport_dirn != "South");
            outport_dirn = "South";
        }
    } else {
        // x_hops == 0 and y_hops == 0
        // this is not possible
        // already checked that in outportCompute() function
        panic("x_hops == y_hops == 0");
    }


std::cout<<"\n\nXY routing \n"<<std::endl;

std::ofstream file;
file.open("~/gem5/XY_path.txt",std::ios_base::app);

file<<"Current router id: "<<my_id<<"\tInput Dirn: "<<inport_dirn<<"\tOutport Dirn: "<<outport_dirn<<"\n";
file.close();


    return m_outports_dirn2idx[outport_dirn];
}

// Template for implementing custom routing algorithm
// using port directions. (Example adaptive)
int
RoutingUnit::outportComputeCustom(RouteInfo route,
                                 int inport,
                                 PortDirection inport_dirn)
{
    panic("%s placeholder executed", __FUNCTION__);
}

} // namespace garnet
} // namespace ruby
} // namespace gem5
