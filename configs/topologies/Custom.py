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

from common import FileSystemConfig
from topologies.BaseTopology import SimpleTopology

from m5.objects import *
from m5.params import *

# Creates a generic Mesh assuming an equal number of cache
# and directory controllers.
# XY routing is enforced (using link weights)
# to guarantee deadlock freedom.


class Custom(SimpleTopology):
    description = "Mesh_XY"

    def __init__(self, controllers):
        self.nodes = controllers

    # Makes a generic mesh
    # assuming an equal number of cache and directory cntrls

    def makeTopology(self, options, network, IntLink, ExtLink, Router):
        nodes = self.nodes
        # Print node type counts
        from collections import Counter
        node_types = [getattr(n, 'type', type(n).__name__) for n in nodes]
        type_counts = Counter(node_types)
        print("Node type counts:")
        for t, c in type_counts.items():
            print(f"  {t}: {c}")

    # Set default weight values (can be changed at runtime)
        w_a = 1  # for weight=1
        w_b = 2  # for weight=2
        w_c = 3  # for weight=3
        w_d = 4  # for weight=4

        # Diagnostic: print MemController count and warn if missing
        mem_ctrl_nodes = [n for n in nodes if getattr(n, 'type', type(n).__name__) == 'MemController']
        print(f"Found {len(mem_ctrl_nodes)} MemController nodes.")
        if len(mem_ctrl_nodes) == 0:
            print("WARNING: No MemController nodes found! You must create MemController objects in your simulation script and add them to the controllers list.")

        num_routers = options.num_cpus
        num_rows = options.mesh_rows
        link_latency = options.link_latency
        router_latency = options.router_latency

        cntrls_per_router, remainder = divmod(len(nodes), num_routers)
        num_columns = int(num_routers / num_rows)

        # Build all routers in a single list (NoI + chiplets if present)
        all_routers = [Router(router_id=i, latency=router_latency) for i in range(num_routers)]
        chiplet_routers_list = []  # List of lists, one per chiplet
        chiplet_int_links = []
        chiplet_link_count = 0
        chiplet_rows = 4
        chiplet_cols = 4
        num_chiplets = getattr(options, 'num_chiplets', 0)
        chiplet_routers_per_chiplet = getattr(options, 'chiplet_routers', 0)
        if num_chiplets > 0 and chiplet_routers_per_chiplet == 16:
            for c in range(num_chiplets):
                base_id = num_routers + c * chiplet_routers_per_chiplet
                chiplet_routers = [Router(router_id=base_id + i, latency=router_latency) for i in range(chiplet_routers_per_chiplet)]
                chiplet_routers_list.append(chiplet_routers)
                all_routers += chiplet_routers
        network.routers = all_routers
        link_count = 0

        network_nodes = []
        remainder_nodes = []
        for node_index in range(len(nodes)):
            if node_index < (len(nodes) - remainder):
                network_nodes.append(nodes[node_index])
            else:
                remainder_nodes.append(nodes[node_index])


        ext_links = []
        mem_ctrl_indices = [2, 8, 5, 11, 12, 18, 15, 21]  # NoI router indices for mem_ctrl_1..8
        mem_ctrl_count = getattr(options, 'num_mem_ctrls', 0)
        mem_ctrl_connected = 0
        l2caches = [n for n in network_nodes if getattr(n, 'type', type(n).__name__) == 'L2Cache_Controller']
        l2cache_count = getattr(options, 'num_l2caches', 0)
        l2cache_connected = 0
        chiplet_router0_indices = []
        if num_chiplets > 0 and chiplet_routers_per_chiplet == 16:
            for c in range(num_chiplets):
                base_id = num_routers + c * chiplet_routers_per_chiplet
                chiplet_router0_indices.append(base_id)

        for i, n in enumerate(network_nodes):
            node_type = getattr(n, 'type', type(n).__name__)
            print(f"Node {i}: type={node_type}")
            cntrl_level, router_id = divmod(i, num_routers)
            # If this node is a memory controller and we have a mapping
            if node_type == 'MemController' and mem_ctrl_connected < mem_ctrl_count:
                target_router_idx = mem_ctrl_indices[mem_ctrl_connected]
                print(f"Connecting mem_ctrl_{mem_ctrl_connected+1} to NoI router {target_router_idx}")
                ext_links.append(
                    ExtLink(
                        link_id=link_count,
                        ext_node=n,
                        int_node=all_routers[target_router_idx],
                        latency=link_latency,
                    )
                )
                link_count += 1
                mem_ctrl_connected += 1
            # If this node is an L2Cache_Controller and we want to connect one to each chiplet
            elif node_type == 'L2Cache_Controller' and l2cache_count == 4 and l2cache_connected < 4 and len(chiplet_router0_indices) == 4:
                chiplet_router_idx = chiplet_router0_indices[l2cache_connected]
                print(f"Connecting L2Cache_Controller {l2cache_connected+1} to chiplet {l2cache_connected} router 0 (router_id={chiplet_router_idx})")
                ext_links.append(
                    ExtLink(
                        link_id=link_count,
                        ext_node=n,
                        int_node=all_routers[chiplet_router_idx],
                        latency=link_latency,
                    )
                )
                link_count += 1
                l2cache_connected += 1
            else:
                ext_links.append(
                    ExtLink(
                        link_id=link_count,
                        ext_node=n,
                        int_node=all_routers[router_id],
                        latency=link_latency,
                    )
                )
                link_count += 1

        for i, node in enumerate(remainder_nodes):
            print(f"Node Type: {node.type}")
            assert i < remainder
            ext_links.append(
                ExtLink(
                    link_id=link_count,
                    ext_node=node,
                    int_node=all_routers[0],
                    latency=link_latency,
                )
            )
            link_count += 1

        # --- Add chiplet mesh links if present ---
        # For overlapping: connect every 4 routers of chiplet A, B, ... to specific NoI routers
        for idx, chiplet in enumerate(chiplet_routers_list):
            # Standard mesh links inside chiplet
            for row in range(chiplet_rows):
                for col in range(chiplet_cols):
                    cidx = col + row * chiplet_cols
                    # East-West
                    if col + 1 < chiplet_cols:
                        east = cidx
                        west = cidx + 1
                        chiplet_int_links.append(IntLink(
                            link_id=link_count + chiplet_link_count,
                            src_node=chiplet[east],
                            dst_node=chiplet[west],
                            src_outport="East",
                            dst_inport="West",
                            latency=link_latency,
                            weight=w_a,
                        ))
                        chiplet_link_count += 1
                        chiplet_int_links.append(IntLink(
                            link_id=link_count + chiplet_link_count,
                            src_node=chiplet[west],
                            dst_node=chiplet[east],
                            src_outport="West",
                            dst_inport="East",
                            latency=link_latency,
                            weight=w_a,
                        ))
                        chiplet_link_count += 1
                    # North-South
                    if row + 1 < chiplet_rows:
                        north = cidx
                        south = cidx + chiplet_cols
                        chiplet_int_links.append(IntLink(
                            link_id=link_count + chiplet_link_count,
                            src_node=chiplet[north],
                            dst_node=chiplet[south],
                            src_outport="North",
                            dst_inport="South",
                            latency=link_latency,
                            weight=w_b,
                        ))
                        chiplet_link_count += 1
                        chiplet_int_links.append(IntLink(
                            link_id=link_count + chiplet_link_count,
                            src_node=chiplet[south],
                            dst_node=chiplet[north],
                            src_outport="South",
                            dst_inport="North",
                            latency=link_latency,
                            weight=w_b,
                        ))
                        chiplet_link_count += 1
            # Overlapping connections for each chiplet
            if idx == 0:
                # Chiplet A
                overlap_map = [
                    ( [0,1,4,5], 0 ),   # chiplet_a[0,1,4,5] to NoI r0
                    ( [2,3,6,7], 1 ),   # chiplet_a[2,3,6,7] to NoI r1
                    ( [8,9,12,13], 6 ), # chiplet_a[8,9,12,13] to NoI r6
                    ( [10,11,14,15], 7 ) # chiplet_a[10,11,14,15] to NoI r7
                ]
            elif idx == 1:
                # Chiplet B
                overlap_map = [
                    ( [0,1,4,5], 3 ),   # chiplet_b[0,1,4,5] to NoI r3
                    ( [2,3,6,7], 4 ),   # chiplet_b[2,3,6,7] to NoI r4
                    ( [8,9,12,13], 9 ), # chiplet_b[8,9,12,13] to NoI r9
                    ( [10,11,14,15], 10 ) # chiplet_b[10,11,14,15] to NoI r10
                ]
            elif idx == 2:
                # Chiplet C
                overlap_map = [
                    ( [0,1,4,5], 13 ),   # chiplet_c[0,1,4,5] to NoI r13
                    ( [2,3,6,7], 14 ),   # chiplet_c[2,3,6,7] to NoI r14
                    ( [8,9,12,13], 19 ), # chiplet_c[8,9,12,13] to NoI r19
                    ( [10,11,14,15], 20 ) # chiplet_c[10,11,14,15] to NoI r20
                ]
                #print("--- Chiplet C connections ---")
                #for chiplet_indices, noi_idx in overlap_map:
                #    noi_router = all_routers[noi_idx]
                #    for ci in chiplet_indices:
                #        chiplet_router = chiplet[ci]
                #        print(f"Connecting chiplet C router {chiplet_router.router_id} <-> NoI router {noi_router.router_id}")
            elif idx == 3:
                # Chiplet D
                overlap_map = [
                    ( [0,1,4,5], 16 ),   # chiplet_d[0,1,4,5] to NoI r16
                    ( [2,3,6,7], 17 ),   # chiplet_d[2,3,6,7] to NoI r17
                    ( [8,9,12,13], 22 ), # chiplet_d[8,9,12,13] to NoI r22
                    ( [10,11,14,15], 23 ) # chiplet_d[10,11,14,15] to NoI r23
                ]
            else:
                overlap_map = []
            for chiplet_indices, noi_idx in overlap_map:
                noi_router = all_routers[noi_idx]
                for ci in chiplet_indices:
                    chiplet_router = chiplet[ci]
                    #print(f"Connecting chiplet router {chiplet_router.router_id} <-> NoI router {noi_router.router_id}")
                    # Bidirectional links
                    chiplet_int_links.append(IntLink(
                        link_id=link_count + chiplet_link_count,
                        src_node=chiplet_router,
                        dst_node=noi_router,
                        src_outport="NoI",
                        dst_inport="Chiplet",
                        latency=link_latency,
                        weight=w_d,
                    ))
                    chiplet_link_count += 1
                    chiplet_int_links.append(IntLink(
                        link_id=link_count + chiplet_link_count,
                        src_node=noi_router,
                        dst_node=chiplet_router,
                        src_outport="Chiplet",
                        dst_inport="NoI",
                        latency=link_latency,
                        weight=w_d,
                    ))
                    chiplet_link_count += 1

        network.ext_links = ext_links

        int_links = []
        # NoI mesh links
        # Only keep specified east-west pairs, all north-south remain
        allowed_east_west_pairs = [
            (1, 2), (4, 5), (7, 8), (10, 11),
            (12, 13), (15, 16), (18, 19), (21, 22)
        ]
        for a, b in allowed_east_west_pairs:
            int_links.append(IntLink(
                link_id=link_count,
                src_node=all_routers[a],
                dst_node=all_routers[b],
                src_outport="East",
                dst_inport="West",
                latency=link_latency,
                weight=w_b,
            ))
            link_count += 1
            int_links.append(IntLink(
                link_id=link_count,
                src_node=all_routers[b],
                dst_node=all_routers[a],
                src_outport="West",
                dst_inport="East",
                latency=link_latency,
                weight=w_b,
            ))
            link_count += 1

        # All north-south mesh links remain unchanged
        for col in range(num_columns):
            for row in range(num_rows):
                if row + 1 < num_rows:
                    north_out = col + (row * num_columns)
                    south_in = col + ((row + 1) * num_columns)
                    int_links.append(
                        IntLink(
                            link_id=link_count,
                            src_node=all_routers[north_out],
                            dst_node=all_routers[south_in],
                            src_outport="North",
                            dst_inport="South",
                            latency=link_latency,
                            weight=w_c,
                        )
                    )
                    link_count += 1
        for col in range(num_columns):
            for row in range(num_rows):
                if row + 1 < num_rows:
                    north_in = col + (row * num_columns)
                    south_out = col + ((row + 1) * num_columns)
                    int_links.append(
                        IntLink(
                            link_id=link_count,
                            src_node=all_routers[south_out],
                            dst_node=all_routers[north_in],
                            src_outport="South",
                            dst_inport="North",
                            latency=link_latency,
                            weight=w_c,
                        )
                    )
                    link_count += 1

        # Add chiplet internal links if present
        if chiplet_int_links:
            int_links += chiplet_int_links


        # --- Add butterfly connections in NoI ---
        butterfly_pairs = [
            (0, 8), (6, 2), (3, 11), (9, 5),
            (12, 20), (18, 14), (15, 23), (21, 17),
            (2, 15), (3, 14), (8, 21), (9, 20)
        ]
        print("Adding butterfly connections between NoI routers:")
        for a, b in butterfly_pairs:
            print(f"  R{a} <-> R{b}")
            int_links.append(IntLink(
                link_id=link_count,
                src_node=all_routers[a],
                dst_node=all_routers[b],
                src_outport="Butterfly",
                dst_inport="Butterfly",
                latency=link_latency,
                weight=w_a,
            ))
            link_count += 1
            int_links.append(IntLink(
                link_id=link_count,
                src_node=all_routers[b],
                dst_node=all_routers[a],
                src_outport="Butterfly",
                dst_inport="Butterfly",
                latency=link_latency,
                weight=w_a,
            ))
            link_count += 1

        # --- Add folded torus links in NoI ---
        folded_torus_pairs = [
            (0, 3), (1, 4), (6, 9), (7, 10),
            (13, 16), (14, 17), (19, 22), (20, 23)
        ]
        print("Adding folded torus connections between NoI routers:")
        for a, b in folded_torus_pairs:
            print(f"  R{a} <-> R{b}")
            int_links.append(IntLink(
                link_id=link_count,
                src_node=all_routers[a],
                dst_node=all_routers[b],
                src_outport="FoldedTorus",
                dst_inport="FoldedTorus",
                latency=link_latency,
                weight=w_a,
            ))
            link_count += 1
            int_links.append(IntLink(
                link_id=link_count,
                src_node=all_routers[b],
                dst_node=all_routers[a],
                src_outport="FoldedTorus",
                dst_inport="FoldedTorus",
                latency=link_latency,
                weight=w_a,
            ))
            link_count += 1

        network.int_links = int_links

    # Register nodes with filesystem
 #   def registerTopology(self, options):
 #       for i in range(options.num_cpus):
 #           FileSystemConfig.register_node(
 #               [i], MemorySize(options.mem_size) // options.num_cpus, i
 #           )
