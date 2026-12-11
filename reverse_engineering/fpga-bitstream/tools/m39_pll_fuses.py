#!/usr/bin/env python3
"""M39/S1b: fuse-level proof that gowin_pack WRITES rPLL configuration.

Context: S1b asked whether the open toolchain can configure a GW1N-2 rPLL
(the stock bitstream carries zero design config — M32). Two hand-placed
variants were packed through apycula gowin_pack (placement bypassed via
hand-crafted PNR JSON; the GW1N-2 has exactly one rPLL tile, ttyp 50 @ X0Y0):

  A: pll_hand.fs    IDIV_SEL=000000 FBDIV_SEL=001111 ODIV_SEL=000010
                    -> idiv=1 fbdiv=16 odiv=2 (PFD 25, CLKOUT 400*, VCO 800)
  B: pll_hand_b.fs  IDIV_SEL=000001 FBDIV_SEL=000111 ODIV_SEL=000100
                    -> idiv=2 fbdiv=8  odiv=4 (PFD 12.5, CLKOUT 100, VCO 400)

(*apicula's CLKOUT model omits the ODIV division — see H-ODIV-SEM note in
docs/06-progress-log.md M39; irrelevant to the fuse-writing question.)

This tool decodes tile (0,0)'s PLL attribute region for A, B and stock, and
diffs the raw bitmaps. Expectation if configuration works end-to-end:
  - A vs B differ exactly in the IDIV/FDIV/ODIV (+pump ICPSEL/LPR/FLDCOUNT)
    fuse bits;
  - both contain the shared-default attribute bits;
  - stock shows only the M32 boilerplate trio (PLLREG0/CODE107/CODE108 = 3).

Usage: tools/oss-cad-suite/py3bin/python3.11 tools/m39_pll_fuses.py
"""
import importlib.resources
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "apicula"))

from apycula.bslib import read_bitstream
import apycula.chipdb as chipdb
from apycula import attrids

FILES = [
    ("variantA", os.path.join(HERE, "..", "work", "s1b_pll", "pll_hand.fs")),
    ("variantB", os.path.join(HERE, "..", "work", "s1b_pll", "pll_hand_b.fs")),
    ("stock",    os.path.join(HERE, "..", "work", "stock", "scope.fs")),
]


def decode_pll_attrs(db, tile):
    """Decode PLL attrs from a tile bitmap (M32 _probe_attrs methodology)."""
    logic = db.rev_logicinfo("PLL")
    fuse = db.shortval[50]["PLL"]
    set_bits = {(r, c) for r in range(len(tile))
                for c in range(len(tile[0])) if tile[r][c] == 1}
    out = {}
    cand = {av: b for av, b in fuse.items()
            if all(x >= 0 for x in av) and b.issubset(set_bits)}
    for av, bits in cand.items():
        if all(bits == bt or not bits.issubset(bt) for bt in cand.values()):
            for idx in av:
                if idx > 0:
                    code, val = logic[idx]
                    name = next((n for n, c in attrids.pll_attrids.items()
                                 if c == code), f"CODE{code}")
                    out[name] = val
    return out, set_bits


def main():
    with importlib.resources.path("apycula", "GW1N-2.msgpack.xz") as path:
        db = chipdb.load_chipdb(path)

    decoded = {}
    bitsets = {}
    for label, fs in FILES:
        if not os.path.exists(fs):
            print(f"{label}: MISSING {fs}")
            continue
        bitmap, _, _, _ = read_bitstream(fs)
        tile = chipdb.tile_bitmap(db, bitmap)[(0, 0)]
        attrs, bits = decode_pll_attrs(db, tile)
        decoded[label] = attrs
        bitsets[label] = bits
        print(f"=== {label}: tile(0,0) {len(bits)} set bits, "
              f"{len(attrs)} decoded attrs ===")
        for k in sorted(attrs, key=str):
            print(f"  {k} = {attrs[k]}")
        print()

    if "variantA" in bitsets and "variantB" in bitsets:
        a, b = bitsets["variantA"], bitsets["variantB"]
        print("=== A vs B raw bit differential (tile 0,0) ===")
        print(f"  A-only bits ({len(a - b)}): {sorted(a - b)}")
        print(f"  B-only bits ({len(b - a)}): {sorted(b - a)}")
        print()
        print("=== A vs B decoded-attr differential ===")
        keys = set(decoded.get("variantA", {})) | set(decoded.get("variantB", {}))
        for k in sorted(keys, key=str):
            va = decoded.get("variantA", {}).get(k, "-")
            vb = decoded.get("variantB", {}).get(k, "-")
            mark = "  <-- DIFFERS" if va != vb else ""
            print(f"  {k}: A={va} B={vb}{mark}")
        print()

    if "stock" in bitsets and "variantA" in bitsets:
        s, a = bitsets["stock"], bitsets["variantA"]
        print("=== stock vs variantA ===")
        print(f"  stock bits NOT in A ({len(s - a)}): {sorted(s - a)}")
        print(f"  A bits NOT in stock ({len(a - s)}): (count {len(a - s)})")
        trio = {(11, 5), (13, 5), (25, 5)}
        print(f"  boilerplate trio in stock: {trio <= s} | in A: {trio <= a}")


if __name__ == "__main__":
    main()
