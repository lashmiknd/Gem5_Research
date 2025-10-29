# Copyright (c) 2010 Advanced Micro Devices, Inc.
#               2016 Georgia Institute of Technology
# All rights reserved.
#
# Redistribution and use in source and binary forms, with or without
# modification, are permitted provided that the following conditions are
# met: redistributions of source code must retain the above copyright
# notice, this list of conditions and the following disclaimer;
# redistributions in binary form must reproduce the above copyright
# notice, this list of conditions and the following disclaimer in the
# documentation and/or other materials provided with the distribution;
# neither the name of the copyright holders nor the names of its
# contributors may be used to endorse or promote products derived from
# this software without specific prior written permission.
#
# THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
# "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
# LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
# A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
# OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
# SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
# LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
# DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
# THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
# (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
# OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

from m5.params import *
from m5.objects import *


from topologies.BaseTopology import SimpleTopology
import math

# Creates a generic Mesh assuming an equal number of cache
# and directory controllers.
# XY routing is enforced (using link weights)
# to guarantee deadlock freedom.

class Custom_pre(SimpleTopology):
    description='Mesh_XY'

    def __init__(self, controllers):
        self.nodes = controllers

    # Makes a generic mesh
    # assuming an equal number of cache and directory cntrls

    def makeTopology(self, options, network, IntLink, ExtLink, Router):
        nodes = self.nodes 

        print(len(nodes))

        # === BEGIN: Node Type Summary ===
        try:
            print("=== Node Type Summary ===")
            type_counts = {}
            for _n in nodes:
                _t = type(_n).__name__
                type_counts[_t] = type_counts.get(_t, 0) + 1
            for _t in sorted(type_counts.keys()):
                print(f"{_t}: {type_counts[_t]}")
            print(f"Total network nodes: {len(nodes)}")
        except Exception as _e:
            print(f"[Node Summary] Skipped due to: {_e}")
        # === END: Node Type Summary ===

        # default values for link latency and router latency.
        # Can be over-ridden on a per link/router basis
        link_latency = options.link_latency
        router_latency = options.router_latency

        # Concentration factor for NoC->NoI routers
        conc_factor = options.concentration_factor
        num_chiplets = options.num_chiplets

        # Compatible only with Garnet 3.0+ only
        # The following assumes square chiplets
        # with equal number of cores per chiplet
        conc_x = int(math.sqrt(conc_factor))
        conc_y = int(math.sqrt(conc_factor))
        chiplets_x = int(math.sqrt(num_chiplets))
        chiplets_y = int(math.sqrt(num_chiplets))
        num_noc_routers = options.num_cpus
        
        cpus_per_chiplet = int(options.num_cpus/num_chiplets)
        cores_x = int(math.sqrt(cpus_per_chiplet))
        cores_y = int(math.sqrt(cpus_per_chiplet))
        num_noc_rows = options.mesh_rows
        num_noc_columns = int(cpus_per_chiplet/ num_noc_rows)
        num_noi_routers = 24#20
        num_noi_rows = 4
        num_noi_columns = 6#5
        mem_ctrls = options.num_mem_ctrls
        
        print("cpus_per_chiplet", cpus_per_chiplet)
        print("Cores_x", cores_x)
        print("Cores_y", cores_y)
	
        # One extra router for extra routers, if any
        total_routers = num_noc_routers + num_noi_routers# + 1
        total_cpus = options.num_cpus + options.num_mem_ctrls
        num_chiplet_cpus = options.num_cpus
        
        print("total_routers", total_routers)
        print("total_cpus", total_cpus)
        print("num_cpus", num_chiplet_cpus)

        # Helper: map (chiplet_x, chiplet_y, local_x, local_y) -> global router/CPU id
        # chiplet index layout (2x2): (0,0),(1,0) on top; (0,1),(1,1) bottom
        def _gid(chiplet_x, chiplet_y, lx, ly):
            chiplet_id = chiplet_y * chiplets_x + chiplet_x   # 0..3
            base = chiplet_id * cpus_per_chiplet              # 0,16,32,48
            return base + (ly * cores_x) + lx                 # local 4x4 -> global

        # # Optional: quick visual verification in the console
        # for _cy in range(chiplets_y):
        #     for _cx in range(chiplets_x):
        #         _first = _gid(_cx, _cy, 0, 0)
        #         _last  = _gid(_cx, _cy, cores_x-1, cores_y-1)
        #         print(f"Chiplet({_cx},{_cy}) -> CPUs/Routers [{_first}..{_last}] (16 total)")

        # Build router ID lists for chiplets
        chiplet_order = [(0,0), (1,0), (0,1), (1,1)]  # Chiplets 1..4
        chiplet_router_ids = []
        for (cx, cy) in chiplet_order:
            ids = []
            for ly in range(cores_y):
                for lx in range(cores_x):
                    ids.append(_gid(cx, cy, lx, ly))
            chiplet_router_ids.append(ids)

        # Assign NoI IDs
        noi_base = num_noc_routers 
        noi_ids = list(range(noi_base, noi_base + num_noi_routers))

        # Debug printout
        print("=== Router Grouping Summary ===")
        total_expected = num_noc_routers  + num_noi_routers
        print(f"Total routers expected: {total_expected}")
        for idx, ids in enumerate(chiplet_router_ids, start=1):
            print(f"Chiplet {idx} NoC routers (16): {ids}")
        print(f"NoI routers (24): {noi_ids}")

        # Create the routers in the topology
        routers = [Router(router_id=i, latency = router_latency, width=options.chiplet_link_width) \
            for i in range(total_routers)]
        network.routers = routers

        # link counter to set unique link ids
        link_count = 0

        # Add all but the remainder nodes to the list of nodes to be uniformly
        # distributed across the network.
        network_nodes = nodes
        print("network_nodes",len(network_nodes))
	
        int_links = []
        ext_links = []

        # Create the mesh links for each chiplet.
        for chiplet_id_y in range(chiplets_y):
            #print("chiplet_id_y", chiplet_id_y)
            for chiplet_id_x in range(chiplets_x):
                #print("chiplet_id_x", chiplet_id_x)
                router_base_x = chiplet_id_x*cores_x + \
                    (chiplet_id_y*chiplets_x*cpus_per_chiplet)
                chiplet_link_width = options.chiplet_link_width
                ext_link_width = options.chiplet_link_width

                # Connect each node to the appropriate router
                for core_id_y in range(cores_y):
                    #print("core_id_y", core_id_y)
                    for core_id_x in range(cores_x):
                        #print("core_id_x", core_id_x)
                        core_id=router_base_x+core_id_x+ \
                                core_id_y*chiplets_x*cores_x
                        chiplet_clk_domain = SrcClockDomain(
                            clock = options.chiplet_clock,
                            voltage_domain = VoltageDomain(
                            voltage = options.sys_voltage))
                        ext_links.append(ExtLink(link_id=link_count,
                            ext_node=network_nodes[core_id],
                            int_node=routers[core_id],
                            width = ext_link_width,
                            clk_domain = chiplet_clk_domain,
                            latency = link_latency))
                        routers[core_id].vcs_per_vnet = options.top_vc
                        #print("ExtLink %d: CPUNode[%d]<->Router[%d]" %(link_count, core_id, core_id))
                        link_count += 1

                # Connect each dir to the appropriate router
                for core_id_y in range(cores_y):
                    #print("core_id_y", core_id_y)
                    for core_id_x in range(cores_x):
                        #print("core_id_x", core_id_x)
                        core_id=router_base_x+core_id_x+ \
                                core_id_y*chiplets_x*cores_x
                        chiplet_clk_domain = SrcClockDomain(
                            clock = options.chiplet_clock,
                            voltage_domain = VoltageDomain(
                            voltage = options.sys_voltage))
                        ext_links.append(ExtLink(link_id=link_count,
                            ext_node=network_nodes[total_cpus+core_id], #ext_node=network_nodes[num_chiplet_cpus+core_id],
                            int_node=routers[core_id],
                            width = ext_link_width,
                            clk_domain = chiplet_clk_domain,
                            latency = link_latency)) 
                        #print("ExtLink %d: DirNode[%d]<->Router[%d]" %(link_count, total_cpus+core_id, core_id))
                        link_count += 1

                # East output to West input links (weight = 1)
                for core_id_y in range(cores_y):
                    for core_id_x in range(cores_x-1):
                        east_out = router_base_x + core_id_x + \
                                (core_id_y * chiplets_x * cores_x)
                        west_in = router_base_x + core_id_x + 1 + \
                                (core_id_y * chiplets_x * cores_x)
                        chiplet_clk_domain = SrcClockDomain(
                            clock = options.chiplet_clock,
                            voltage_domain = VoltageDomain(
                            voltage = options.sys_voltage))
                        int_links.append(IntLink(link_id=link_count,
                                                 src_node=routers[east_out],
                                                 dst_node=routers[west_in],
                                                 src_outport="East",
                                                 dst_inport="West",
                                                 latency = link_latency,
                                                 width = chiplet_link_width,
                                                 clk_domain = chiplet_clk_domain,
                                                 weight=1))
                        #print("IntLink %d: Router[%d]->Router[%d]" %(link_count, east_out, west_in))
                        link_count += 1
                        routers[east_out].clk_domain = chiplet_clk_domain
                        routers[west_in].clk_domain = chiplet_clk_domain
                        routers[east_out].width = chiplet_link_width
                        routers[west_in].width = chiplet_link_width

                # West output to East input links (weight = 1)
                for core_id_y in range(cores_y):
                    for core_id_x in range(cores_x-1):
                        east_in = router_base_x + core_id_x + \
                                (core_id_y * chiplets_x * cores_x)
                        west_out = router_base_x + core_id_x + 1 + \
                                (core_id_y * chiplets_x * cores_x)
                        chiplet_clk_domain = SrcClockDomain(
                            clock = options.chiplet_clock,
                            voltage_domain = VoltageDomain(
                            voltage = options.sys_voltage))
                        int_links.append(IntLink(link_id=link_count,
                                                 src_node=routers[west_out],
                                                 dst_node=routers[east_in],
                                                 src_outport="West",
                                                 dst_inport="East",
                                                 latency = link_latency,
                                                 width = chiplet_link_width,
                                                 clk_domain = chiplet_clk_domain,
                                                 weight=1))
                        #print("IntLink %d: Router[%d]->Router[%d]" %(link_count, west_out, east_in))
                        link_count += 1
                        routers[west_out].clk_domain = chiplet_clk_domain
                        routers[east_in].clk_domain = chiplet_clk_domain
                        routers[west_out].width = chiplet_link_width
                        routers[east_in].width = chiplet_link_width

                # North output to South input links (weight = 2)
                for core_id_y in range(cores_y-1):
                    for core_id_x in range(cores_x):
                        north_out = router_base_x + core_id_x + \
                                (core_id_y * chiplets_x * cores_x)
                        south_in = router_base_x + core_id_x + \
                                ((core_id_y + 1) * chiplets_x * cores_x)
                        int_links.append(IntLink(link_id=link_count,
                                                 src_node=routers[north_out],
                                                 dst_node=routers[south_in],
                                                 src_outport="North",
                                                 dst_inport="South",
                                                 latency = link_latency,
                                                 width = chiplet_link_width,
                                                 clk_domain = chiplet_clk_domain,
                                                 weight=2))
                        #print("IntLink %d: Router[%d]->Router[%d]" %(link_count, north_out, south_in))
                        link_count += 1
                        routers[north_out].clk_domain = chiplet_clk_domain
                        routers[south_in].clk_domain = chiplet_clk_domain
                        routers[north_out].width = chiplet_link_width
                        routers[south_in].width = chiplet_link_width

                # South output to North input links (weight = 2)
                for core_id_y in range(cores_y-1):
                    for core_id_x in range(cores_x):
                        north_in = router_base_x + core_id_x + \
                                (core_id_y * chiplets_x * cores_x)
                        south_out = router_base_x + core_id_x + \
                                ((core_id_y + 1) * chiplets_x * cores_x)
                        chiplet_clk_domain = SrcClockDomain(
                            clock = options.chiplet_clock,
                            voltage_domain = VoltageDomain(
                            voltage = options.sys_voltage))
                        int_links.append(IntLink(link_id=link_count,
                                                 src_node=routers[south_out],
                                                 dst_node=routers[north_in],
                                                 src_outport="South",
                                                 dst_inport="North",
                                                 latency = link_latency,
                                                 width = chiplet_link_width,
                                                 clk_domain = chiplet_clk_domain,
                                                 weight=2))
                        #print("IntLink %d: Router[%d]->Router[%d]" %(link_count, south_out, north_in))
                        link_count += 1
                        routers[south_out].clk_domain = chiplet_clk_domain
                        routers[north_in].clk_domain = chiplet_clk_domain
                        routers[south_out].width = chiplet_link_width
                        routers[north_in].width = chiplet_link_width

        # Connect NoC to NoI routers
        # These are the TSV links 
        bridge_link_width = options.tsv_width
        for row in range(num_noc_rows*chiplets_y):
            for col in range(num_noc_columns*chiplets_x):
                noc_router = col + (row * num_noc_columns*int(math.sqrt(num_chiplets)))
                #noi_col = int((col)/conc_x) #int((col+1)/conc_x)
                #noi_row = int(row/conc_y)    
                
                #print("NoI router:%d",noi_router)
                if (row <4 and col<4): 
                    #print("Chiplet 1 column: %d row: %d",col,row)
                    noi_col = int((col)/conc_x) #int((col+1)/conc_x)
                    noi_row = int(row/conc_y)
                elif (row <4 and col>3): 
                    #print("Chiplet 2 column: %d row: %d",col,row)
                    noi_col = int((col)/conc_x)+1 #int((col+1)/conc_x)
                    noi_row = int(row/conc_y)       
                elif (row >3 and col<4): 
                    #print("Chiplet 3 column: %d row: %d",col,row)
                    noi_col = int((col)/conc_x)+1 #int((col+1)/conc_x)
                    noi_row = int(row/conc_y)
                elif (row >3 and col>3): 
                    #print("Chiplet 4 column: %d row: %d",col,row)
                    noi_col = int((col)/conc_x)+2 #int((col+1)/conc_x)
                    noi_row = int(row/conc_y)
                else:
                    #print("***** column: %d row: %d",col,row)
                    noi_col = int((col)/conc_x) #int((col+1)/conc_x)
                    noi_row = int(row/conc_y)
                    #print("NoI column: %d row: %d",noi_col,noi_row)  
                                                                          
                #    noi_router = noi_router+1
                noi_router = num_noc_routers + noi_col + (noi_row * num_noi_columns)
                #print("noi_router: %d ",noi_router)
                chip_serdes = True
                noi_serdes = True
                if (options.chiplet_link_width == options.tsv_width):
                    chip_serdes = False
                if (options.interposer_link_width == options.tsv_width):
                    noi_serdes = False

                bridge_clk_domain = SrcClockDomain(
                    clock = options.tsv_clock,
                    voltage_domain = VoltageDomain(
                    voltage = options.sys_voltage))
                int_links.append(IntLink(link_id=link_count,
                                         src_node=routers[noc_router],
                                         dst_node=routers[noi_router],
                                         src_outport="Down",
                                         dst_inport="Up",
                                         width = bridge_link_width,
                                         src_serdes = chip_serdes,
                                         dst_serdes = noi_serdes,
                                         clk_domain = bridge_clk_domain,
                                         src_cdc = True,
                                         latency = link_latency,
                                         weight=4))
                #print("IntLink %d: NoCRouter[%d]->NoIRouter[%d]" %(link_count, noc_router, noi_router))
                link_count += 1

                bridge_clk_domain = SrcClockDomain(
                    clock = options.tsv_clock,
                    voltage_domain = VoltageDomain(
                    voltage = options.sys_voltage))
                int_links.append(IntLink(link_id=link_count,
                                         src_node=routers[noi_router],
                                         dst_node=routers[noc_router],
                                         src_outport="Up",
                                         dst_inport="Down",
                                         latency = link_latency,
                                         width = bridge_link_width,
                                         dst_serdes = chip_serdes,
                                         src_serdes = noi_serdes,
                                         clk_domain = bridge_clk_domain,
                                         dst_cdc = True,
                                         weight=4))
                #print("IntLink %d: NoIRouter[%d]->NoCRouter[%d]" %(link_count, noi_router, noc_router))
                link_count += 1
                routers[noi_router].vcs_per_vnet = options.bottom_vc

        # Additional connections - Connect NoC to MCNoI routers
        #print("Additional connections***") 
        for row in range(num_noc_rows*chiplets_y):
            for col in range(num_noc_columns*chiplets_x):
                noc_router = col + (row * num_noc_columns*int(math.sqrt(num_chiplets)))
                #print("NoI router:%d",noi_router)
                
                if ((row <4) and ((col==3) or (col==4))): 
                    #print("Chiplet 1 column: %d row: %d",col,row)
                    noi_col = int((col)/conc_x) #int((col+1)/conc_x)
                    noi_row = int(row/conc_y)
                    noi_router = num_noc_routers + noi_col + (noi_row * num_noi_columns) + (col%2)
                elif (row <4 and col==7): 
                    #print("Chiplet 2 column: %d row: %d",col,row)
                    noi_col = int((col)/conc_x)+1 #int((col+1)/conc_x)
                    noi_row = int(row/conc_y)
                    noi_router = num_noc_routers + noi_col + (noi_row * num_noi_columns) + 1       
                elif (row >3 and ((col==0) or (col==3))): 
                    #print("Chiplet 3 column: %d row: %d",col,row)
                    noi_col = int((col)/conc_x)+1 #int((col+1)/conc_x)
                    noi_row = int(row/conc_y)
                    noi_router = num_noc_routers + noi_col + (noi_row * num_noi_columns) + (col-1) - (col%2)
                elif (row >3 and col==4): 
                    #print("Chiplet 4 column: %d row: %d",col,row)
                    noi_col = int((col)/conc_x)+2 #int((col+1)/conc_x)
                    noi_row = int(row/conc_y)
                    noi_router = num_noc_routers + noi_col + (noi_row * num_noi_columns) - 1
                else:
                    continue     
                                                                      
                #    noi_router = noi_router+1
                #noi_router = num_noc_routers + noi_col + (noi_row * num_noi_columns)
                #print("noi_router: %d ",noi_router)
                chip_serdes = True
                noi_serdes = True
                if (options.chiplet_link_width == options.tsv_width):
                    chip_serdes = False
                if (options.interposer_link_width == options.tsv_width):
                    noi_serdes = False

                bridge_clk_domain = SrcClockDomain(
                    clock = options.tsv_clock,
                    voltage_domain = VoltageDomain(
                    voltage = options.sys_voltage))
                int_links.append(IntLink(link_id=link_count,
                                         src_node=routers[noc_router],
                                         dst_node=routers[noi_router],
                                         src_outport="Down",
                                         dst_inport="Up",
                                         width = bridge_link_width,
                                         src_serdes = chip_serdes,
                                         dst_serdes = noi_serdes,
                                         clk_domain = bridge_clk_domain,
                                         src_cdc = True,
                                         latency = link_latency,
                                         weight=4))
                #print("IntLink %d: NoCRouter[%d]->NoIRouter[%d]" %(link_count, noc_router, noi_router))
                link_count += 1

                bridge_clk_domain = SrcClockDomain(
                    clock = options.tsv_clock,
                    voltage_domain = VoltageDomain(
                    voltage = options.sys_voltage))
                int_links.append(IntLink(link_id=link_count,
                                         src_node=routers[noi_router],
                                         dst_node=routers[noc_router],
                                         src_outport="Up",
                                         dst_inport="Down",
                                         latency = link_latency,
                                         width = bridge_link_width,
                                         dst_serdes = chip_serdes,
                                         src_serdes = noi_serdes,
                                         clk_domain = bridge_clk_domain,
                                         dst_cdc = True,
                                         weight=4))
                #print("IntLink %d: NoIRouter[%d]->NoCRouter[%d]" %(link_count, noi_router, noc_router))
                link_count += 1
                routers[noi_router].vcs_per_vnet = options.bottom_vc

        # Create NoI
        # East output to West input links (weight = 1)
        noi_link_width = options.interposer_link_width
        noi_router_base = num_noc_routers
        for row in range(num_noi_rows):
            for col in range(num_noi_columns):
                if ((col == 1 and row < 2) or (col == 2 and row > 1)):
                    noi_router_1 = noi_router_base + (row * num_noi_columns) + col
                    noi_router_2 = noi_router_base + (row * num_noi_columns) + 1 + col + 2
                    mc_clk_domain = SrcClockDomain(
                        clock=options.mem_clock,
                        voltage_domain=VoltageDomain(
                            voltage=options.sys_voltage))
                    int_links.append(IntLink(link_id=link_count,
                                             src_node=routers[noi_router_1],
                                             dst_node=routers[noi_router_2],
                                             latency=link_latency,
                                             width=noi_link_width,
                                             clk_domain=mc_clk_domain,
                                             weight=2))
                    #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" % (link_count, noi_router_1, noi_router_2))
                    link_count += 1
                    int_links.append(IntLink(link_id=link_count,
                                             src_node=routers[noi_router_2],
                                             dst_node=routers[noi_router_1],
                                             latency=link_latency,
                                             width=noi_link_width,
                                             clk_domain=mc_clk_domain,
                                             weight=2))
                    #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" % (link_count, noi_router_2, noi_router_1))
                    link_count += 1

                #print("Begin Torus connection***")
                if ((col == 2 and row < 2) or (col == 0 and row > 1)):
                    noi_router_1 = noi_router_base + (row * num_noi_columns) + col
                    noi_router_2 = noi_router_base + (row * num_noi_columns) + 1 + col + 2
                    mc_clk_domain = SrcClockDomain(
                        clock=options.mem_clock,
                        voltage_domain=VoltageDomain(
                            voltage=options.sys_voltage))
                    int_links.append(IntLink(link_id=link_count,
                                             src_node=routers[noi_router_1],
                                             dst_node=routers[noi_router_2],
                                             latency=link_latency,
                                             width=noi_link_width,
                                             clk_domain=mc_clk_domain,
                                             weight=2))
                    #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" % (link_count, noi_router_1, noi_router_2))
                    link_count += 1
                    int_links.append(IntLink(link_id=link_count,
                                             src_node=routers[noi_router_2],
                                             dst_node=routers[noi_router_1],
                                             latency=link_latency,
                                             width=noi_link_width,
                                             clk_domain=mc_clk_domain,
                                             weight=2))
                    #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" % (link_count, noi_router_2, noi_router_1))
                    link_count += 1

                if ((col == 1 or col == 4) and row > 1):
                    noi_router_1 = noi_router_base + (row * num_noi_columns) + col
                    noi_router_2 = noi_router_base + (row * num_noi_columns) + 1 + col
                    mc_clk_domain = SrcClockDomain(
                        clock=options.mem_clock,
                        voltage_domain=VoltageDomain(
                            voltage=options.sys_voltage))
                    int_links.append(IntLink(link_id=link_count,
                                             src_node=routers[noi_router_1],
                                             dst_node=routers[noi_router_2],
                                             latency=link_latency,
                                             width=noi_link_width,
                                             clk_domain=mc_clk_domain,
                                             weight=2))
                    #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" % (link_count, noi_router_1, noi_router_2))
                    link_count += 1
                    int_links.append(IntLink(link_id=link_count,
                                             src_node=routers[noi_router_2],
                                             dst_node=routers[noi_router_1],
                                             latency=link_latency,
                                             width=noi_link_width,
                                             clk_domain=mc_clk_domain,
                                             weight=2))
                    #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" % (link_count, noi_router_2, noi_router_1))
                    link_count += 1

                if ((col == 0 and row < 2) or (col == 3 and row < 2)):
                    noi_router_1 = noi_router_base + (row * num_noi_columns) + col
                    noi_router_2 = noi_router_base + (row * num_noi_columns) + 1 + col
                    mc_clk_domain = SrcClockDomain(
                        clock=options.mem_clock,
                        voltage_domain=VoltageDomain(
                            voltage=options.sys_voltage))
                    int_links.append(IntLink(link_id=link_count,
                                             src_node=routers[noi_router_1],
                                             dst_node=routers[noi_router_2],
                                             latency=link_latency,
                                             width=noi_link_width,
                                             clk_domain=mc_clk_domain,
                                             weight=2))
                    #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" % (link_count, noi_router_1, noi_router_2))
                    link_count += 1
                    int_links.append(IntLink(link_id=link_count,
                                             src_node=routers[noi_router_2],
                                             dst_node=routers[noi_router_1],
                                             latency=link_latency,
                                             width=noi_link_width,
                                             clk_domain=mc_clk_domain,
                                             weight=2))
                    #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" % (link_count, noi_router_2, noi_router_1))
                    link_count += 1
                   

        for col in range(num_noi_columns):
            for row in range(num_noi_rows):
            	'''if ((row + 2 < num_noi_rows)):
                   noi_router_1 = noi_router_base + (row*num_noi_columns) + col
                   noi_router_2 = noi_router_base + ((row+1)*num_noi_columns) + col + num_noi_columns
                   mc_clk_domain = SrcClockDomain(
                       clock = options.mem_clock,
                       voltage_domain = VoltageDomain(
                       voltage = options.sys_voltage))
                   int_links.append(IntLink(link_id=link_count,
                                            src_node=routers[noi_router_1],
                                            dst_node=routers[noi_router_2],
                                            latency = link_latency,
                                            width = noi_link_width,
                                            clk_domain = mc_clk_domain,
                                            weight=2))
                   print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" %(link_count, noi_router_1, noi_router_2))
                   link_count += 1
                   int_links.append(IntLink(link_id=link_count,
                                            src_node=routers[noi_router_2],
                                            dst_node=routers[noi_router_1],
                                            latency = link_latency,
                                            width = noi_link_width,
                                            clk_domain = mc_clk_domain,
                                            weight=2))
                   print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" %(link_count, noi_router_2, noi_router_1))
                   link_count += 1'''
            	if ((row == 1)):
                   noi_router_1 = noi_router_base + (row*num_noi_columns) + col
                   noi_router_2 = noi_router_base + ((row+1)*num_noi_columns) + col 
                   mc_clk_domain = SrcClockDomain(
                       clock = options.mem_clock,
                       voltage_domain = VoltageDomain(
                       voltage = options.sys_voltage))
                   int_links.append(IntLink(link_id=link_count,
                                            src_node=routers[noi_router_1],
                                            dst_node=routers[noi_router_2],
                                            latency = link_latency,
                                            width = noi_link_width,
                                            clk_domain = mc_clk_domain,
                                            weight=2))
                   #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" %(link_count, noi_router_1, noi_router_2))
                   link_count += 1
                   int_links.append(IntLink(link_id=link_count,
                                            src_node=routers[noi_router_2],
                                            dst_node=routers[noi_router_1],
                                            latency = link_latency,
                                            width = noi_link_width,
                                            clk_domain = mc_clk_domain,
                                            weight=2))
                   #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" %(link_count, noi_router_2, noi_router_1))
                   link_count += 1
            	if (row + 2 == num_noi_rows):
                   noi_router_1 = noi_router_base + (row*num_noi_columns) + col
                   noi_router_2 = noi_router_base + ((row+1)*num_noi_columns) + col
                   mc_clk_domain = SrcClockDomain(
                       clock = options.mem_clock,
                       voltage_domain = VoltageDomain(
                       voltage = options.sys_voltage))
                   int_links.append(IntLink(link_id=link_count,
                                            src_node=routers[noi_router_1],
                                            dst_node=routers[noi_router_2],
                                            latency = link_latency,
                                            width = noi_link_width,
                                            clk_domain = mc_clk_domain,
                                            weight=2))
                   #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" %(link_count, noi_router_1, noi_router_2))
                   link_count += 1
                   int_links.append(IntLink(link_id=link_count,
                                            src_node=routers[noi_router_2],
                                            dst_node=routers[noi_router_1],
                                            latency = link_latency,
                                            width = noi_link_width,
                                            clk_domain = mc_clk_domain,
                                            weight=2))
                   #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" %(link_count, noi_router_2, noi_router_1))
                   link_count += 1
            	if (row == 0):
                   noi_router_1 = noi_router_base + (row*num_noi_columns) + col
                   noi_router_2 = noi_router_base + ((row+1)*num_noi_columns) + col
                   mc_clk_domain = SrcClockDomain(
                       clock = options.mem_clock,
                       voltage_domain = VoltageDomain(
                       voltage = options.sys_voltage))
                   int_links.append(IntLink(link_id=link_count,
                                            src_node=routers[noi_router_1],
                                            dst_node=routers[noi_router_2],
                                            latency = link_latency,
                                            width = noi_link_width,
                                            clk_domain = mc_clk_domain,
                                            weight=2))
                   #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" %(link_count, noi_router_1, noi_router_2))
                   link_count += 1
                   int_links.append(IntLink(link_id=link_count,
                                            src_node=routers[noi_router_2],
                                            dst_node=routers[noi_router_1],
                                            latency = link_latency,
                                            width = noi_link_width,
                                            clk_domain = mc_clk_domain,
                                            weight=2))
                   #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" %(link_count, noi_router_2, noi_router_1))
                   link_count += 1

        #print("Begin butterfly connection***")
        for row in range(num_noi_rows):
            for col in range(num_noi_columns):
                #print("col:%d", col)
                if (col + 1 < num_noi_columns):
                   if ((col%3==0) and (row%2==0)):
                      noi_router_1 = noi_router_base + (row*num_noi_columns) + col
                      noi_router_2 = noi_router_base + (row*num_noi_columns) + 8 + col
                      mc_clk_domain = SrcClockDomain(
                          clock = options.mem_clock,
                           voltage_domain = VoltageDomain(
                           voltage = options.sys_voltage))
                      int_links.append(IntLink(link_id=link_count,
                                               src_node=routers[noi_router_1],
                                               dst_node=routers[noi_router_2],
                                               latency = link_latency,
                                               width = noi_link_width,
                                               clk_domain = mc_clk_domain,
                                               weight=1))
                      #print("Column %d: Row %d" %(col, row))
                      #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" %(link_count, noi_router_1, noi_router_2))
                      link_count += 1
                      int_links.append(IntLink(link_id=link_count,
                                               src_node=routers[noi_router_2],
                                               dst_node=routers[noi_router_1],
                                               latency = link_latency,
                                               width = noi_link_width,
                                               clk_domain = mc_clk_domain,
                                               weight=1))
                      #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" %(link_count, noi_router_2, noi_router_1))
                      #print("col: %d",col)
                      link_count += 1
                   if ((col%3==0) and ((row+1)%2==0)):
                      noi_router_1 = noi_router_base + (row*num_noi_columns) + col
                      noi_router_2 = noi_router_base + (row*num_noi_columns) - 4 + col
                      mc_clk_domain = SrcClockDomain(
                          clock = options.mem_clock,
                           voltage_domain = VoltageDomain(
                           voltage = options.sys_voltage))
                      int_links.append(IntLink(link_id=link_count,
                                               src_node=routers[noi_router_1],
                                               dst_node=routers[noi_router_2],
                                               latency = link_latency,
                                               width = noi_link_width,
                                               clk_domain = mc_clk_domain,
                                               weight=1))
                      #print("Column %d: Row %d" %(col, row))
                      #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" %(link_count, noi_router_1, noi_router_2))
                      link_count += 1
                      int_links.append(IntLink(link_id=link_count,
                                               src_node=routers[noi_router_2],
                                               dst_node=routers[noi_router_1],
                                               latency = link_latency,
                                               width = noi_link_width,
                                               clk_domain = mc_clk_domain,
                                               weight=1))
                      #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" %(link_count, noi_router_2, noi_router_1))
                      #print("col: %d",col)
                      link_count += 1
                   if ((col==2) and (row<2)):
                      noi_router_1 = noi_router_base + (row*num_noi_columns) + col
                      noi_router_2 = noi_router_base + (row*num_noi_columns) + col + 13
                      mc_clk_domain = SrcClockDomain(
                          clock = options.mem_clock,
                           voltage_domain = VoltageDomain(
                           voltage = options.sys_voltage))
                      int_links.append(IntLink(link_id=link_count,
                                               src_node=routers[noi_router_1],
                                               dst_node=routers[noi_router_2],
                                               latency = link_latency,
                                               width = noi_link_width,
                                               clk_domain = mc_clk_domain,
                                               weight=1))
                      #print("Column %d: Row %d" %(col, row))
                      #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" %(link_count, noi_router_1, noi_router_2))
                      link_count += 1
                      int_links.append(IntLink(link_id=link_count,
                                               src_node=routers[noi_router_2],
                                               dst_node=routers[noi_router_1],
                                               latency = link_latency,
                                               width = noi_link_width,
                                               clk_domain = mc_clk_domain,
                                               weight=1))
                      #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" %(link_count, noi_router_2, noi_router_1))
                      #print("col: %d",col)
                      link_count += 1
                   if ((col==2) and (row>1)):
                      noi_router_1 = noi_router_base + (row*num_noi_columns) + col
                      noi_router_2 = noi_router_base + (row*num_noi_columns) + col - 11
                      mc_clk_domain = SrcClockDomain(
                          clock = options.mem_clock,
                           voltage_domain = VoltageDomain(
                           voltage = options.sys_voltage))
                      int_links.append(IntLink(link_id=link_count,
                                               src_node=routers[noi_router_1],
                                               dst_node=routers[noi_router_2],
                                               latency = link_latency,
                                               width = noi_link_width,
                                               clk_domain = mc_clk_domain,
                                               weight=1))
                      #print("Column %d: Row %d" %(col, row))
                     # print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" %(link_count, noi_router_1, noi_router_2))
                      link_count += 1
                      int_links.append(IntLink(link_id=link_count,
                                               src_node=routers[noi_router_2],
                                               dst_node=routers[noi_router_1],
                                               latency = link_latency,
                                               width = noi_link_width,
                                               clk_domain = mc_clk_domain,
                                               weight=1))
                      #print("IntLink %d: NoIRouter[%d]->NoIRouter[%d]" %(link_count, noi_router_2, noi_router_1))
                      #print("col: %d",col)
                      link_count += 1                          
                                                                                                                                                           
        # Connect MCs
        mcs_per_noi_router = int(mem_ctrls/(2*num_noi_rows))
        noi_router_base = num_noc_routers 
        #print("num_noi_rows: %d",num_noi_rows)
        # East
        for row in range(num_noi_rows):
            #noi_router = noi_router_base + (row * num_noi_columns)+2
            if(row<2):
               #print("row: %d",row)
               noi_router = noi_router_base + (row * num_noi_columns)+2
            if(row>1):
               #print("row: %d",row)
               noi_router = noi_router_base + (row * num_noi_columns)               
            for mc in range(mcs_per_noi_router):
                mc_id = options.num_cpus + (row*mcs_per_noi_router) + mc
                mc_clk_domain = SrcClockDomain(
                    clock = options.mem_clock,
                    voltage_domain = VoltageDomain(
                    voltage = options.sys_voltage))
                ext_links.append(ExtLink(link_id=link_count,
                    ext_node=network_nodes[mc_id],
                    int_node=routers[noi_router],
                    width = noi_link_width,
                    clk_domain = mc_clk_domain,
                    latency = link_latency))
                #print("ExtLink %d: MCNode[%d]<->NoIRouter[%d]" %(link_count, mc_id, noi_router))
                link_count += 1

                '''mc_clk_domain = SrcClockDomain(
                    clock = options.mem_clock,
                    voltage_domain = VoltageDomain(
                    voltage = options.sys_voltage))
                print("ExtLink %d: DirMCNode[%d]<->NoIRouter[%d]" %(link_count, total_cpus+mc_id, noi_router))
                ext_links.append(ExtLink(link_id=link_count,
                    ext_node=network_nodes[total_cpus+mc_id], #ext_node=network_nodes[num_chiplet_cpus+mc_id],
                    int_node=routers[noi_router],
                    width = noi_link_width,
                    clk_domain = mc_clk_domain,
                    latency = link_latency))
                
                link_count += 1'''

        # West 
        for row in range(num_noi_rows):
            #noi_router = noi_router_base + ((row+1) * num_noi_columns) - 1
            if(row<2):
               print("row: %d",row)
               noi_router = noi_router_base + ((row+1) * num_noi_columns) - 1
            if(row>1):
               print("row: %d",row)
               noi_router = noi_router_base + ((row+1) * num_noi_columns) - 3
            for mc in range(mcs_per_noi_router):
                mc_id = options.num_cpus + num_noi_rows*mcs_per_noi_router + (row*mcs_per_noi_router) + mc
                mc_clk_domain = SrcClockDomain(
                    clock = options.mem_clock,
                    voltage_domain = VoltageDomain(
                    voltage = options.sys_voltage))
                ext_links.append(ExtLink(link_id=link_count,
                    ext_node=network_nodes[mc_id],
                    int_node=routers[noi_router],
                    width = noi_link_width,
                    clk_domain = mc_clk_domain,
                    latency = link_latency))
                #print("ExtLink %d: MCNode[%d]<->NoIRouter[%d]" %(link_count, mc_id, noi_router))
                link_count += 1

                '''mc_clk_domain = SrcClockDomain(
                    clock = options.mem_clock,
                    voltage_domain = VoltageDomain(
                    voltage = options.sys_voltage))
                ext_links.append(ExtLink(link_id=link_count,
                    ext_node=network_nodes[total_cpus+mc_id], #ext_node=network_nodes[num_chiplet_cpus+mc_id],
                    int_node=routers[noi_router],
                    width = noi_link_width,
                    clk_domain = mc_clk_domain,
                    latency = link_latency))
                print("ExtLink %d: DirMCNode[%d]<->Router[%d]" %(link_count, total_cpus+mc_id, noi_router))
                link_count += 1'''

        extra_nodes = len(network_nodes) - (2*(options.num_cpus)+options.num_mem_ctrls)
        extra_starting_node = (2*(options.num_cpus)+options.num_mem_ctrls)
        #print("extra_starting_node: ",extra_starting_node)
        #print("Extra nodes: ",extra_nodes)
        for extradir in range(extra_nodes):
            mc_clk_domain = SrcClockDomain(
                clock = options.mem_clock,
                voltage_domain = VoltageDomain(
                voltage = options.sys_voltage))
            ext_links.append(ExtLink(link_id=link_count,
                ext_node=network_nodes[extra_starting_node + extradir],
                int_node=routers[0],#routers[-1],
                width = noi_link_width,
                clk_domain = mc_clk_domain,
                latency = link_latency))
            #print("ExtLink %d: ExtraDirNode(%d)<->Router[%d]" %(link_count, (extra_starting_node + extradir), len(routers)-1))
            link_count += 1   

        #print("Test ")
        network.int_links = int_links
        network.ext_links = ext_links