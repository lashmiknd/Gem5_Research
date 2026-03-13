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


#ifndef __MEM_RUBY_NETWORK_GARNET_0_ROUTINGUNIT_HH__
#define __MEM_RUBY_NETWORK_GARNET_0_ROUTINGUNIT_HH__

#include "mem/ruby/common/Consumer.hh"
#include "mem/ruby/common/NetDest.hh"
#include "mem/ruby/network/garnet/CommonTypes.hh"
#include "mem/ruby/network/garnet/GarnetNetwork.hh"
#include "mem/ruby/network/garnet/flit.hh"

#include <array>
#include <cstdint>

#pragma once
extern int g_dest_router;
extern bool region_data_collected;

namespace gem5
{

namespace ruby
{

namespace garnet
{

class InputUnit;
class Router;
class SimplePredictor; // forward declaration (predictor implementation is optional)

class RoutingUnit
{
  public:
    RoutingUnit(Router *router);
    // Per-router short history for proactive predictor (fixed-size)
    // Stored as 8-bit values: congestion percent (0..100) and activity (0..100)
    static const int ProactiveWindowSize = 10;

    // Sample new values into the circular history buffers. Values are expected
    // to be 0..100 (percent scaled) and will be stored as uint8_t.
    void sample_and_update_history(uint8_t buffer_occupancy_percent,
                                   uint8_t activity_percent);

    // Retrieve copies of the stored histories into std::array containers.
    void get_history_arrays(std::array<uint8_t, ProactiveWindowSize> &out_cong,
                            std::array<uint8_t, ProactiveWindowSize> &out_age) const;

    // Run predictor (will internally respect sample interval) and store
    // predicted values into members. Safe to call each router wakeup.
    // When PROACTIVE_GWO is not enabled, this will be a no-op.
    void run_proactive_predictor();
  // Accessors for predicted values
    uint8_t get_predicted_congestion() const { return m_predicted_congestion; }
    float get_predicted_aging() const { return m_predicted_aging; }
    int outportCompute(RouteInfo route,
                      int inport,
                      PortDirection inport_dirn);

    // Topology-agnostic Routing Table based routing (default)
    void addRoute(std::vector<NetDest>& routing_table_entry);
    void addWeight(int link_weight);

    // get output port from routing table
    int  lookupRoutingTable(int vnet, NetDest net_dest, int dest_router);
    int  CustomRouting(int vnet, NetDest net_dest, int dest_router);
    int  GWORouting(int vnet, NetDest net_dest, int dest_router,
            const RouteInfo &route);

    // Topology-specific direction based routing
    void addInDirection(PortDirection inport_dirn, int inport);
    void addOutDirection(PortDirection outport_dirn, int outport);

    // Routing for Mesh
    int outportComputeXY(RouteInfo route,
                         int inport,
                         PortDirection inport_dirn);

    // Custom Routing Algorithm using Port Directions
    int outportComputeCustom(RouteInfo route,
                             int inport,
                             PortDirection inport_dirn);

    // Returns true if vnet is present in the vector
    // of vnets or if the vector supports all vnets.
    bool supportsVnet(int vnet, std::vector<int> sVnets);


  private:
    Router *m_router;

    // Routing Table
    std::vector<std::vector<NetDest>> m_routing_table;
    std::vector<int> m_weight_table;

    // Inport and Outport direction to idx maps
    std::map<PortDirection, int> m_inports_dirn2idx;
    std::map<int, PortDirection> m_inports_idx2dirn;
    std::map<int, PortDirection> m_outports_idx2dirn;
    std::map<PortDirection, int> m_outports_dirn2idx;

  // Per-router circular history buffers for proactive prediction
  uint8_t m_congestion_history[ProactiveWindowSize];
  uint8_t m_aging_history[ProactiveWindowSize];
  int m_history_index = 0; // next write index (0..ProactiveWindowSize-1)

  // Simple predictor instance (allocated when PROACTIVE_GWO is enabled)
  SimplePredictor *m_predictor = nullptr;
  // Last predictions (valid when predictor is present)
  uint8_t m_predicted_congestion = 0; // 0..100
  float m_predicted_aging = 0.0f;     // 0..1

  // GWO prototype configuration (can be moved to Python Params later)
  bool enable_gwo;
  int gwo_update_interval; // how often to refresh/update weights (in router activity ticks)
  double gwo_w_alpha;
  double gwo_w_beta;
  double gwo_w_delta;

  // Proactive tuning knobs (per-router, runtime-configurable in future)
  // Weight subtracted from alpha/beta based on predicted congestion (0..1)
  double m_proactive_penalty_weight = 0.3;
  // Multiplier to boost delta contribution when predicted congestion/aging exceed thresholds
  double m_proactive_delta_boost = 1.5;
  // Thresholds for triggering delta boost (congestion: 0..100 percent, aging: 0..1)
  uint8_t m_proactive_delta_cong_threshold = 80; // percent
  double m_proactive_delta_age_threshold = 0.7;  // normalized
};

} // namespace garnet
} // namespace ruby
} // namespace gem5

#endif // __MEM_RUBY_NETWORK_GARNET_0_ROUTINGUNIT_HH__
