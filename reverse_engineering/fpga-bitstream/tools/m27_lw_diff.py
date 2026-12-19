#!/usr/bin/env python3
"""M27: diff-fuzz the CLOCK_LOC "n1" BUFS[0] = CLK footprint.

probe_M (internal net clocked onto long-wire 0) vs its no-constraint baseline
(identical design). Every bit the constraint ADDED is part of the LW entry
mechanism's fuse footprint. Labels:
  - per-tile diff counts
  - center-band tiles cross-referenced against chipdb mux tables (which
    dest/src bitset each flipped bit belongs to)
  - all other tiles listed for manual inspection

Usage: python3 m27_lw_diff.py
"""
import importlib.resources
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from apycula.chipdb import load_chipdb
from apycula.bslib import read_bitstream
from apycula import chipdb

HERE = os.path.dirname(os.path.abspath(__file__))
M = "/tmp/m27b/probe_M.fs" if os.path.exists("/tmp/m27b/probe_M.fs") \
    else os.path.join(HERE, "..", "work", "oracle", "probe_M.fs")
B = os.path.join(HERE, "..", "work", "oracle", "probe_M_base.fs")

with importlib.resources.path('apycula', 'GW1N-2.msgpack.xz') as path:
    db = load_chipdb(path)

bm_m, _, _, _ = read_bitstream(M)
bm_b, _, _, _ = read_bitstream(B)

tm = chipdb.tile_bitmap(db, bm_m, empty=True)
tb = chipdb.tile_bitmap(db, bm_b, empty=True)

# geometry: same as tile_bitmap
y = 0
geom = []
for idx in range(db.rows):
    x = 0
    for jdx in range(db.cols):
        td = db[idx, jdx]
        geom.append(((idx, jdx), y, x, td.width, td.height))
        x += td.width
    y += td.height

from collections import defaultdict
per_tile = defaultdict(list)
for (pos, ty, tx, w, h) in geom:
    tile_m = tm.get(pos)
    tile_b = tb.get(pos, [])
    if tile_m is None:
        continue
    for r in range(len(tile_m)):
        rowm = tile_m[r]
        rowb = tile_b[r] if r < len(tile_b) else []
        for c in range(w):
            bm_ = rowm[c] if c < len(rowm) else 0
            bb = rowb[c] if c < len(rowb) else 0
            if bm_ != bb:
                per_tile[pos].append((ty + r, tx + c, bb, bm_))

print(f"tiles with diffs: {len(per_tile)}; total diff bits: "
      f"{sum(len(v) for v in per_tile.values())}")
for pos in sorted(per_tile):
    td = db[pos[0], pos[1]]
    bits = per_tile[pos]
    up = sum(1 for _, _, a, b in bits if a == 0 and b == 1)
    print(f"  tile db{pos} (named R{pos[0]+1}C{pos[1]+1}) ttyp {td.ttyp}: "
          f"{len(bits)} bits ({up} set)")

# cross-reference center-band tiles against mux tables
print("\n== mux-table labels for center-band diffs ==")
for pos in sorted(per_tile):
    if not (pos[0] in (0, 9, 18) and 7 <= pos[1] <= 12):
        continue
    td = db[pos[0], pos[1]]
    bits = {(tr, tc) for tr, tc, _, _ in per_tile[pos]}
    local = {(r - 0, c - 0) for r, c, _, _ in
             [(ty, tx, a, b) for ty, tx, a, b in per_tile[pos]]}
    # tile-local coords: subtract tile origin
    oy = next(y0 for p, y0, x0, w, h in geom if p == pos)
    ox = next(x0 for p, y0, x0, w, h in geom if p == pos)
    loc = {(tr - oy, tc - ox) for tr, tc, _, _ in per_tile[pos]}
    print(f"-- db{pos} ttyp {td.ttyp}: {len(loc)} local bits set/changed")
    for tname in ('pips', 'clock_pips'):
        tbl = getattr(td, tname, None) or {}
        for dest, srcs in tbl.items():
            if not isinstance(srcs, dict):
                continue
            for src, sbits in srcs.items():
                hit = loc & set(sbits)
                if hit:
                    print(f"   {tname}: {dest} <- {src}: {len(hit)} bit(s) "
                          f"changed, {sorted(hit)[:6]}")