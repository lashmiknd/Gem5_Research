import os
import matplotlib.pyplot as plt
import numpy as np
import re

# Use absolute path from workspace root
stats_file = os.path.join(os.path.dirname(__file__), '../src/mem/ruby/network/garnet/collated_router_stats.txt')
if not os.path.exists(stats_file):
    # Try direct path from workspace root
    stats_file = os.path.join(os.path.dirname(__file__), '../src/mem/ruby/network/garnet/collated_router_stats.txt')
    if not os.path.exists(stats_file):
        stats_file = os.path.join(os.getcwd(), 'src/mem/ruby/network/garnet/collated_router_stats.txt')

router_temps = {}

with open(stats_file, "r") as f:
    lines = f.readlines()
    router_id = None
    temp = None
    for line in lines:
        rid_match = re.match(r"RouterID: (\d+)", line)
        temp_match = re.match(r"Temperature: ([\d\.]+)", line)
        if rid_match:
            router_id = int(rid_match.group(1))
        if temp_match and router_id is not None:
            temp = float(temp_match.group(1))
            # Store the last temperature for each router
            router_temps[router_id] = temp
            router_id = None

def plot_heatmap(router_ids, rows, cols, title, filename, use_vmin=False):
    heatmap = np.zeros((rows, cols))
    for idx, rid in enumerate(router_ids):
        row = idx // cols
        col = idx % cols
        # Always fill missing routers with default value
        temp = router_temps.get(rid, 25.0)
        heatmap[row, col] = temp
    plt.figure(figsize=(6, 5))
    if use_vmin:
        plt.imshow(heatmap, cmap='hot', interpolation='nearest', vmin=25)
    else:
        plt.imshow(heatmap, cmap='hot', interpolation='nearest')
    plt.colorbar(label='Temperature (°C)')
    plt.title(title)
    plt.xlabel('Column')
    plt.ylabel('Row')
    plt.tight_layout()
    plt.savefig(filename)
    plt.close()

# NoI: routers 0-23 (4x6)
plot_heatmap(list(range(0, 24)), 4, 6, 'NoI Thermal Profile (Routers 0-23)', 'NoI_thermal_heatmap.png', use_vmin=False)
# Chiplet 1: routers 24-39 (4x4)
plot_heatmap(list(range(24, 40)), 4, 4, 'Chiplet 1 Thermal Profile (Routers 24-39)', 'chiplet1_thermal_heatmap.png', use_vmin=True)
# Chiplet 2: routers 40-55 (4x4)
plot_heatmap(list(range(40, 56)), 4, 4, 'Chiplet 2 Thermal Profile (Routers 40-55)', 'chiplet2_thermal_heatmap.png', use_vmin=True)
# Chiplet 3: routers 56-71 (4x4)
plot_heatmap(list(range(56, 72)), 4, 4, 'Chiplet 3 Thermal Profile (Routers 56-71)', 'chiplet3_thermal_heatmap.png', use_vmin=True)
# Chiplet 4: routers 72-87 (4x4)
plot_heatmap(list(range(72, 88)), 4, 4, 'Chiplet 4 Thermal Profile (Routers 72-87)', 'chiplet4_thermal_heatmap.png', use_vmin=True)

def plot_collated_chip_heatmap():
    # Layout: chiplets (each 4x4) stacked at top, NoI (4x6) at bottom
    total_rows = 4*4 + 4  # 16 rows for chiplets, 4 rows for NoI
    total_cols = max(6, 4)  # 6 columns for NoI, 4 for chiplets
    chip_heatmap = np.full((total_rows, total_cols), 25.0)
    # Fill chiplets (each 4x4, stacked at top)
    for chiplet in range(4):
        base_rid = 24 + chiplet*16
        for idx, rid in enumerate(range(base_rid, base_rid+16)):
            row = chiplet*4 + (idx // 4)
            col = idx % 4
            chip_heatmap[row, col] = router_temps.get(rid, 25.0)
    # Fill NoI (bottom 4 rows, 6 cols)
    for idx, rid in enumerate(range(0, 24)):
        row = 16 + (idx // 6)
        col = idx % 6
        chip_heatmap[row, col] = router_temps.get(rid, 25.0)
    plt.figure(figsize=(8, 12))
    plt.imshow(chip_heatmap, cmap='hot', interpolation='nearest', vmin=25)
    plt.colorbar(label='Temperature (°C)')
    plt.title('Collated Chip Thermal Profile Heatmap')
    plt.xlabel('Column')
    plt.ylabel('Row')
    plt.tight_layout()
    plt.savefig('chip_collated_thermal_heatmap.png')
    plt.close()

plot_collated_chip_heatmap()

def plot_chiplet_topview_heatmap():
    # Arrange 4 chiplets (each 4x4) in a 2x2 grid: total 8x8
    chiplet_ids = [list(range(24, 40)), list(range(40, 56)), list(range(56, 72)), list(range(72, 88))]
    heatmap = np.full((8, 8), 25.0)
    for chiplet_idx, ids in enumerate(chiplet_ids):
        # Determine chiplet position in 2x2 grid
        chiplet_row = chiplet_idx // 2
        chiplet_col = chiplet_idx % 2
        for idx, rid in enumerate(ids):
            local_row = idx // 4
            local_col = idx % 4
            global_row = chiplet_row * 4 + local_row
            global_col = chiplet_col * 4 + local_col
            heatmap[global_row, global_col] = router_temps.get(rid, 25.0)
    plt.figure(figsize=(8, 8))
    plt.imshow(heatmap, cmap='hot', interpolation='nearest', vmin=25)
    plt.colorbar(label='Temperature (°C)')
    plt.title('Chiplet Routers Top-View Thermal Profile (IDs 24-87)')
    plt.xlabel('Column')
    plt.ylabel('Row')
    plt.tight_layout()
    plt.savefig('chiplet_topview_thermal_heatmap.png')
    plt.close()

plot_chiplet_topview_heatmap()

print("Heatmaps generated: NoI_thermal_heatmap.png, chiplet1_thermal_heatmap.png, chiplet2_thermal_heatmap.png, chiplet3_thermal_heatmap.png, chiplet4_thermal_heatmap.png")
print("Collated chip heatmap generated: chip_collated_thermal_heatmap.png")
print("Top-view chiplet heatmap generated: chiplet_topview_thermal_heatmap.png")
