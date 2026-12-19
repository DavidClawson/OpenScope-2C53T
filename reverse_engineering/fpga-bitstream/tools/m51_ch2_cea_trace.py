#!/usr/bin/env python3
"""M51: backward-trace the BSRAM write-enable cones to find the CH2 gate.

Why: M50b found BSRAM_3 wrote NOTHING under m_capture's +force_arm/+force_run
recipe — the recipe forces only the CH1 CEA-gate flop pair (R13C4_Q2/R13C3_Q2,
via R13C2_LUT4_3 INIT 0x3300). Before S3 acceptance can cover CH2, we need
the CH2 run/done flop pair: the structural equivalent behind BSRAM_3's CEA.

Method: apycula routing-graph backward walk (m44's vendored+fixed tracer),
starting at each BSRAM bel's CEA port node (tile-local wire 'CE1'), walking
upstream through pips / LUT input pins / FF F-pins / inter-tile spines until
cones die; dead ends classified by the bel label driving the wire.

Positive control: BSRAM_0's cone MUST show the already-known CH1 answers
(R13C4_Q2 / R13C3_Q2 region, tiles around grid rows 12-13 cols 1-3); if the
control fails to reproduce known facts, CH2's output is not trustworthy.

Naming: netlist R{row+1}C{col+1}; chipdb grid = (row, col) zero-based.

Usage: tools/oss-cad-suite/py3bin/python3.11 tools/m51_ch2_cea_trace.py
       [--maxtiles N]
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
os.chdir(HERE)          # m44 expects cwd=tools for its imports/paths

from m44_global_cones import (TileCache, trace_backward, NETLIST)  # noqa: E402
from apycula.chipdb import load_chipdb, tile_bitmap               # noqa: E402
from apycula.bslib import read_bitstream                          # noqa: E402
import m44_global_cones as m44                                    # noqa: E402

STOCK_FS = m44.STOCK_FS


def rc(r, c):
    return f"R{r+1}C{c+1}"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--fs", default=STOCK_FS)
    ap.add_argument("--maxtiles", type=int, default=400)
    args = ap.parse_args()

    db = load_chipdb(os.path.join(HERE, "apicula", "apycula", "GW1N-2.msgpack.xz"))
    bm = tile_bitmap(db, read_bitstream(args.fs)[0])
    tc = TileCache(db, bm)

    targets = [
        ("BSRAM_0 (CH1, POSITIVE CONTROL)", (9, 1)),
        ("BSRAM_3 (CH2, TARGET)",           (9, 16)),
    ]
    for label, (r, c) in targets:
        pm = db[r, c].bels["BSRAM"].portmap
        cea_node = pm["CEA"]                    # tile-local wire, e.g. 'CE1'
        print("=" * 72)
        print(f"{label} @ {rc(r,c)}  CEA pin -> tile wire '{cea_node}'")
        print("=" * 72)
        st, srcs, end_tiles, leaves = trace_backward(tc, db, (r, c, cea_node),
                                                     args.maxtiles)
        print(f"stats: {st}")
        print("dead-end source classes:", dict(srcs.most_common(8)))
        print(f"leaf/dead-end samples ({len(leaves)}):")
        for (lr, lc), wire, lab in leaves:
            print(f"    {rc(lr,lc):8s} wire={wire:24s} {lab}")
        hot = [f"{rc(t[0],t[1])}:{n}" for t, n in end_tiles.most_common(8)]
        print("end-tile hotspot:", ", ".join(hot))
        # known-answer check (control only): the CH1 gate pair lives around
        # R13C2_LUT4_3 / R13C3_Q2 / R13C4_Q2 = grid rows 12, cols 1..3
        if "CONTROL" in label:
            zone = {t for t in end_tiles if t[0] in (11, 12, 13) and t[1] in (0, 1, 2, 3)}
            print("known-answer check — end-tiles in CH1 gate zone "
                  "(R12-14, C1-4):", sorted(rc(*t) for t in zone) or "NONE (!!)")
        print()


if __name__ == "__main__":
    main()