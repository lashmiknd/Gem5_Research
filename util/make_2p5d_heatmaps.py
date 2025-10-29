#!/usr/bin/env python3
"""
make_2p5d_heatmaps.py  (v1.1)
See previous message for details.
"""
from __future__ import annotations
import argparse, os, re
from collections import defaultdict
def read_memctrl_stats(path: str) -> pd.DataFrame:
    """Parse collated_memctrl_stats.txt for memory controller activity (router_id activity_value)."""
    ids, vals = [], []
    with open(path, 'r', encoding='utf-8', errors='ignore') as f:
        for line in f:
            parts = line.strip().split()
            if len(parts) >= 2:
                try:
                    ids.append(int(parts[0]))
                    vals.append(float(parts[1]))
                except Exception:
                    continue
    if not ids:
        raise ValueError("No memory controller stats found in file.")
    return pd.DataFrame({'router_id': ids, 'mem_activity': vals})

# Map MCNode IDs to NoI Router IDs (from user mapping)
MC_TO_ROUTER = {
    64: 66,
    65: 72,
    66: 76,
    67: 82,
    68: 69,
    69: 75,
    70: 79,
    71: 85,
}
from typing import Tuple, Dict, Optional
import numpy as np, pandas as pd, matplotlib.pyplot as plt

def _read_mapping(mapping_csv: str) -> pd.DataFrame:
    df = pd.read_csv(mapping_csv); df.columns=[c.strip().lower() for c in df.columns]
    required={'router_id','layer','row','col'}
    if not required.issubset(set(df.columns)): raise ValueError(f"Mapping CSV must contain {sorted(required)}")
    if 'chiplet' not in df.columns: df['chiplet']=np.nan
    df['layer']=df['layer'].astype(str).str.strip().str.lower()
    if not set(df['layer'].unique()).issubset({'chiplet','noi','hbm'}): raise ValueError("layer must be chiplet, NoI, or HBM")
    for c in ['router_id','row','col']: df[c]=df[c].astype(int)
    return df

def _try_read_temps_as_table(path: str) -> Optional[pd.DataFrame]:
    try: df=pd.read_csv(path, sep=None, engine='python')
    except Exception: return None
    df.columns=[c.strip().lower() for c in df.columns]
    id_cols=[c for c in df.columns if c in {'router_id','router','id','routerid'}]
    t_cols=[c for c in df.columns if c in {'temp','temperature','value'}]
    if not id_cols or not t_cols:
        if df.shape[1] >= 2: df=df.iloc[:,:2].copy(); df.columns=['router_id','temp']
        else: return None
    else: df=df[[id_cols[0], t_cols[0]]].copy(); df.columns=['router_id','temp']
    df['router_id']=df['router_id'].astype(int); df['temp']=pd.to_numeric(df['temp'], errors='coerce')
    df=df.dropna(subset=['temp']).reset_index(drop=True); return df

def _parse_temps_from_stats_text(path: str) -> pd.DataFrame:
    patt = re.compile(r"""(?:^|\s)routers\[(\d+)\]\.(?:temperature|temp)\s*=\s*([+-]?\d+(?:\.\d+)?(?:[eE][+-]?\d+)?)""")
    patt2= re.compile(r"""(?:^|\s)(?:system\.[\w\.]+)?routers\[(\d+)\]\.(?:temperature|temp)\s*=\s*([+-]?\d+(?:\.\d+)?(?:[eE][+-]?\d+)?)""")
    # Support "RouterID: X ... Temperature: 25.00 C"
    rid_p = re.compile(r'RouterID:\s*(\d+)', re.I)
    tmp_p = re.compile(r'Temperature:\s*([+-]?\d+(?:\.\d+)?)\s*C', re.I)
    ids, vals = [], []
    with open(path,'r',encoding='utf-8',errors='ignore') as f:
        block=''; 
        for line in f:
            if line.strip().startswith('---'):
                m1=rid_p.search(block); m2=tmp_p.search(block)
                if m1 and m2: ids.append(int(m1.group(1))); vals.append(float(m2.group(1)))
                block=''; continue
            block+=line
        # last block
        m1=rid_p.search(block); m2=tmp_p.search(block)
        if m1 and m2: ids.append(int(m1.group(1))); vals.append(float(m2.group(1)))
    if not ids: raise ValueError("No temperatures found in stats file.")
    return pd.DataFrame({'router_id': ids, 'temp': vals})

def read_temps(path: str) -> pd.DataFrame:
    df=_try_read_temps_as_table(path)
    if df is not None: return df
    return _parse_temps_from_stats_text(path)

def build_grid(df_layer: pd.DataFrame, nrows:int, ncols:int, ambient:float)->np.ndarray:
    grid=np.full((nrows,ncols), np.nan, float)
    agg=df_layer.groupby(['row','col'])['temp'].mean().reset_index()
    for _,r in agg.iterrows():
        rr,cc,v=int(r['row']),int(r['col']),float(r['temp'])
        if 0<=rr<nrows and 0<=cc<ncols: grid[rr,cc]=v
    return np.where(np.isnan(grid), ambient, grid)

def _maybe_gridlines(show: bool):
    if not show: return
    ax=plt.gca()
    ax.set_xticks(np.arange(-0.5, ax.get_xlim()[1], 1), minor=True)
    ax.set_yticks(np.arange(-0.5, ax.get_ylim()[1], 1), minor=True)
    ax.grid(which='minor', linestyle=':', linewidth=0.6, alpha=0.6)

def _annotate_cells(grid: np.ndarray):
    h,w=grid.shape
    for i in range(h):
        for j in range(w):
            plt.text(j, i, f"{grid[i,j]:.1f}", ha='center', va='center', fontsize=8, color='k', alpha=0.8)

def save_heatmap(grid, title, outpath, vmin, vmax, show_grid, annotate):
    plt.figure()
    im=plt.imshow(grid, origin='lower', interpolation='nearest', vmin=vmin, vmax=vmax)
    _maybe_gridlines(show_grid)
    if annotate: _annotate_cells(grid)
    plt.title(title); plt.colorbar(im, fraction=0.046, pad=0.04)
    plt.tight_layout(); plt.savefig(outpath, dpi=220); plt.close()

def save_combined_package_heatmap(noi_grid, chiplet_grids, chiplet_rows, chiplet_cols, layout, gap,
                                  outpath, vmin, vmax, alpha_chiplets, show_grid, chiplet_boxes, chiplet_labels, noi_rows, noi_cols):
    tiles_r, tiles_c = layout
    # NoI grid matches the package grid size (chiplets + HBMs)
    # Force package grid to 2 rows × 4 columns for 4 chiplets + 4 HBMs
    package_rows = 2
    package_cols = 4
    package_h = package_rows * chiplet_rows + (package_rows-1)*gap
    package_w = package_cols * chiplet_cols + (package_cols-1)*gap
    plt.figure()
    from scipy.ndimage import zoom
    noi_grid_stretched = zoom(noi_grid, (package_h/noi_grid.shape[0], package_w/noi_grid.shape[1]), order=1)
    im_bg=plt.imshow(noi_grid_stretched, origin='lower', interpolation='nearest',
                     extent=[0,package_w,0,package_h], vmin=vmin, vmax=vmax)
    # Overlay chiplets in correct positions
    # Overlay chiplets and HBMs in alternating layout
    # Row 0: chiplet A, hbm A, chiplet B, hbm B
    # Row 1: hbm C, chiplet C, hbm D, chiplet D
    for r in range(package_rows):
        for c in range(package_cols):
            # Chiplet positions
            if (r == 0 and c in [0,2]) or (r == 1 and c in [1,3]):
                chiplet_id = (r*2) + (c//2)
                if chiplet_id in chiplet_grids:
                    grid = chiplet_grids[chiplet_id]
                    x0 = c*(chiplet_cols+gap)
                    x1 = x0+chiplet_cols
                    y0 = r*(chiplet_rows+gap)
                    y1 = y0+chiplet_rows
                    plt.imshow(grid, origin='lower', interpolation='nearest',
                               extent=[x0,x1,y0,y1], vmin=vmin, vmax=vmax, alpha=alpha_chiplets)
                    if chiplet_boxes:
                        plt.plot([x0,x1,x1,x0,x0],[y0,y0,y1,y1,y0], linewidth=1.2, alpha=0.9, color='blue')
                    if chiplet_labels:
                        label=f"Chiplet {chr(ord('A')+int(chiplet_id))}"
                        plt.text((x0+x1)/2, (y0+y1)/2, label, ha='center', va='center', fontsize=9, alpha=0.8, color='blue')
            # HBM positions
            else:
                hbm_id = (r*2) + (c//2)
                hbm_grid = None
                x0 = c*(chiplet_cols+gap)
                x1 = x0+chiplet_cols
                y0 = r*(chiplet_rows+gap)
                y1 = y0+chiplet_rows
                plt.gca().add_patch(plt.Rectangle((x0, y0), chiplet_cols, chiplet_rows, fill=True, color='red', alpha=0.3, linewidth=1.2))
                plt.text((x0+x1)/2, (y0+y1)/2, f"HBM {chr(ord('A')+hbm_id)}", ha='center', va='center', fontsize=9, alpha=0.8, color='red')
    if show_grid:
        ax=plt.gca(); ax.set_xticks(np.arange(0.5, package_w, 1), minor=True)
        ax.set_yticks(np.arange(0.5, package_h, 1), minor=True)
        ax.grid(which='minor', linestyle=':', linewidth=0.5, alpha=0.5)
    plt.title("2.5D Package Heatmap (NoI fits package grid + Chiplets/HBMs overlay)")
    plt.colorbar(im_bg, fraction=0.046, pad=0.04)
    plt.xlim(0,package_w); plt.ylim(0,package_h)
    plt.tight_layout(); plt.savefig(outpath, dpi=240); plt.close()

def main():
    ap=argparse.ArgumentParser()
    ap.add_argument("--temps", required=True)
    ap.add_argument("--mapping", required=True)
    ap.add_argument("--memctrl-stats", type=str, default=None, help="Path to collated_memctrl_stats.txt")
    ap.add_argument("--chiplet-rows", type=int, default=4)
    ap.add_argument("--chiplet-cols", type=int, default=4)
    ap.add_argument("--noi-rows", type=int, default=4)
    ap.add_argument("--noi-cols", type=int, default=6)
    ap.add_argument("--chiplet-layout", type=str, default="2x2")
    ap.add_argument("--gap", type=int, default=1)
    ap.add_argument("--ambient", type=float, default=25.0)
    ap.add_argument("--outdir", type=str, default="out")
    ap.add_argument("--vmin", type=float, default=None)
    ap.add_argument("--vmax", type=float, default=None)
    ap.add_argument("--grid", action="store_true")
    ap.add_argument("--annotate", action="store_true")
    ap.add_argument("--chiplet-boxes", action="store_true")
    ap.add_argument("--chiplet-labels", action="store_true")
    ap.add_argument("--alpha", type=float, default=0.82)
    args=ap.parse_args()
    os.makedirs(args.outdir, exist_ok=True)
    mapping=_read_mapping(args.mapping); temps=read_temps(args.temps)
    merged=mapping.merge(temps, on='router_id', how='left')
    if merged['temp'].isna().sum()>0:
        print(f"[WARN] {merged['temp'].isna().sum()} routers missing temp; filling with ambient={args.ambient:.2f}°C")
    merged['temp']=merged['temp'].fillna(args.ambient)
    # If memory controller stats provided, merge with router stats
    if args.memctrl_stats:
        mem_df = read_memctrl_stats(args.memctrl_stats)
        mem_df['router_id'] = mem_df['router_id'].astype(int)
        # Merge mem_activity into merged DataFrame
        merged = merged.merge(mem_df[['router_id','mem_activity']], on='router_id', how='left')
        # Fill missing mem_activity with 0
        merged['mem_activity'] = merged['mem_activity'].fillna(0)
        # Optionally, add mem_activity to temp for routers connected to MCs (for visualization)
        merged['temp_plus_mem'] = merged['temp'] + merged['mem_activity']
    merged.to_csv(os.path.join(args.outdir,"merged_values.csv"), index=False)
    vmin=args.vmin if args.vmin is not None else float(merged['temp'].min())
    vmax=args.vmax if args.vmax is not None else float(merged['temp'].max())
    if vmin>=vmax: vmax=vmin+1e-3
    noi_df=merged[merged['layer'].str.lower()=='noi'][['row','col','temp']]
    noi_grid=build_grid(noi_df, args.noi_rows, args.noi_cols, args.ambient)
    save_heatmap(noi_grid, "NoI 4×6 Heatmap", os.path.join(args.outdir,"noi_heatmap.png"),
                 vmin, vmax, args.grid, args.annotate)
    # If memory controller stats provided, generate a heatmap for memory activity
    if args.memctrl_stats:
        noi_mem_df = merged[merged['layer'].str.lower()=='noi'][['row','col','mem_activity']]
        noi_mem_grid = build_grid(noi_mem_df.rename(columns={'mem_activity':'temp'}), args.noi_rows, args.noi_cols, 0)
        save_heatmap(noi_mem_grid, "NoI Memory Activity Heatmap", os.path.join(args.outdir,"noi_mem_heatmap.png"),
                     vmin=None, vmax=None, show_grid=args.grid, annotate=args.annotate)
        # Also, heatmap for temp+mem_activity
        noi_temp_mem_df = merged[merged['layer'].str.lower()=='noi'][['row','col','temp_plus_mem']]
        noi_temp_mem_grid = build_grid(noi_temp_mem_df.rename(columns={'temp_plus_mem':'temp'}), args.noi_rows, args.noi_cols, args.ambient)
        save_heatmap(noi_temp_mem_grid, "NoI Temp+MemActivity Heatmap", os.path.join(args.outdir,"noi_temp_mem_heatmap.png"),
                     vmin=None, vmax=None, show_grid=args.grid, annotate=args.annotate)
    tiles_r, tiles_c = [int(x) for x in args.chiplet_layout.lower().split('x')]
    chip_df=merged[merged['layer'].str.lower()=='chiplet'].copy()
    if chip_df['chiplet'].isna().all(): chip_df['chiplet']=0
    chiplet_grids={}
    for cid, sub in chip_df.groupby('chiplet'):
        grid=build_grid(sub[['row','col','temp']], args.chiplet_rows, args.chiplet_cols, args.ambient)
        save_heatmap(grid, f"Chiplet {int(cid)} 4×4 Heatmap",
                     os.path.join(args.outdir,f"chiplet_{int(cid)}_heatmap.png"),
                     vmin, vmax, args.grid, args.annotate)
        chiplet_grids[int(cid)]=grid
    if not noi_df.empty:
        save_combined_package_heatmap(
            noi_grid=noi_grid, chiplet_grids=chiplet_grids,
            chiplet_rows=args.chiplet_rows, chiplet_cols=args.chiplet_cols,
            layout=(tiles_r, tiles_c), gap=args.gap,
            outpath=os.path.join(args.outdir,"package_heatmap.png"),
            vmin=vmin, vmax=vmax, alpha_chiplets=args.alpha,
            show_grid=args.grid, chiplet_boxes=args.chiplet_boxes, chiplet_labels=args.chiplet_labels,
            noi_rows=args.noi_rows, noi_cols=args.noi_cols)
    print(f"[DONE] Outputs → {os.path.abspath(args.outdir)}")

if __name__=="__main__": main()
