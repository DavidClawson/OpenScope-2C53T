#!/usr/bin/env python3
"""M40: the stock rPLL config surface was NEXT DOOR — tile (1,0)/ttyp-88.

Discovery path (see docs/06-progress-log.md M39/M40):
- M39 (S1b): packing a configured rPLL wrote ZERO attribute bits — because the
  Education GW1N-1P5C.fse gives ttyp-50 (grid @(0,0)) only a 7-row PLL
  shortval fragment (the trim boilerplate M32 saw). Explains EX0312 at data
  level: the Education bundle cannot express rPLL config on ttyp-50.
- Enumerating ALL shortval tables across the Education .fse files revealed
  ttyp **88** in the SAME device file carrying a **1351-row** PLL table.
  ttyp 88 sits on the grid at **(1,0)** — directly below the PLL interface
  tile — with ZERO bels, so the unpacker's bel-gated PLL attr decode never
  looked there. Invisible since M4.

This tool decodes stock tile (1,0) with the native ttyp-88 table using the
vendored parse_attrvals/pll_attrs_refine, proves bit-level completeness
(every non-pip bit covered; decoded assignment round-trips to exactly the
observed bits), and prints the stock PLL configuration.

Controls built in:
- All 18 gw_sh probe bitstreams have EMPTY tiles at (1,0): the Education flow
  never programmed this tile. Whatever wrote the stock config was not the
  Education toolchain (full IDE or bespoke bitstream authoring).
- Round-trip: reconstructing fuses from the decoded attr set must reproduce
  the observed non-pip bit set exactly (no residuals, no extras).

Usage: tools/oss-cad-suite/py3bin/python3.11 tools/m40_pll_tile10.py
"""
import glob
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "apicula"))

from apycula.bslib import read_bitstream
import apycula.chipdb as chipdb
from apycula.chipdb import load_chipdb, get_shortval_fuses
import apycula.gowin_unpack as gu
from apycula import attrids

STOCK = os.path.join(HERE, "..", "work", "stock", "scope.fs")


def analyze(db, fs, label):
    bitmap, _, _, _ = read_bitstream(fs)
    bm = chipdb.tile_bitmap(db, bitmap)
    if (1, 0) not in bm:
        print(f"{label}: tile (1,0) EMPTY (all-zero)")
        return None
    tile = bm[(1, 0)]
    sb = {(r, c) for r in range(len(tile))
          for c in range(len(tile[0])) if tile[r][c] == 1}

    # routing explanation (exact pip selections)
    t = db.tiles[88]
    pip_bits = set()
    npip = 0
    for dest, srcs in list(t.pips.items()) + list((t.clock_pips or {}).items()):
        used = set()
        for m_, b in srcs.items():
            if b and set(b) <= sb:
                used |= set(b)
                npip += 1
        pip_bits |= used & sb
    nonpip = sb - pip_bits

    gu._device = "GW1N-2"
    rev = db.rev_logicinfo('PLL')
    raw = gu.parse_attrvals(tile, rev, db.shortval[88]['PLL'],
                            attrids.pll_attrids, "PLL")
    refined = gu.pll_attrs_refine(raw)

    print(f"=== {label}: tile (1,0) {len(sb)} set bits "
          f"= {len(pip_bits)} routing ({npip} pip sel) + {len(nonpip)} attr")
    print(f"    raw decoded fields: {len(raw)} | refined modes: {sorted(refined)}")

    # round-trip: attrs set -> fuses == nonpip ?
    # mirror parse_attrvals naming: pll_attrids reverse, CODE{n} fallback
    code_to_name = {}
    for n, c in attrids.pll_attrids.items():
        code_to_name.setdefault(c, n)

    def name_of(code):
        return code_to_name.get(code, f"CODE{code}")

    attrs = set()
    unmapped = []
    rev_items = [(i, av) for i, av in (rev.items() if hasattr(rev, 'items') else []) if av]
    for k, v in raw.items():
        hit = next((i for i, av in rev_items if name_of(av[0]) == k and av[1] == v), None)
        if hit is None:
            unmapped.append((k, v))
            continue
        attrs.add(hit)
    rebuilt = get_shortval_fuses(db, 88, attrs, 'PLL')
    missing = nonpip - rebuilt
    extra = rebuilt - sb
    print(f"    round-trip: rebuilt {len(rebuilt)} bits | "
          f"missing {len(missing)} {sorted(missing)[:8]} | "
          f"extra(out-of-tile) {len(extra)}")
    if unmapped:
        print(f"    unmapped fields (naming gap, benign): {unmapped}")
    return raw, refined, nonpip, rebuilt


def main():
    db = load_chipdb(os.path.join(HERE, "apicula", "apycula", "GW1N-2.msgpack.xz"))
    r = analyze(db, STOCK, "stock")
    print()
    probes = sorted(glob.glob(os.path.join(HERE, "..", "work", "oracle", "probe_*.fs")))
    empties = 0
    for p in probes:
        bitmap, _, _, _ = read_bitstream(p)
        bm = chipdb.tile_bitmap(db, bitmap)
        if (1, 0) not in bm:
            empties += 1
        else:
            analyze(db, p, os.path.basename(p))
    print(f"probe control: {empties}/{len(probes)} gw_sh probes have EMPTY tile (1,0)")
    if r:
        raw, refined, nonpip, rebuilt = r
        print()
        print("=== STOCK rPLL CONFIG (tile (1,0)/ttyp-88, vendor-decoder verdict) ===")
        for m in sorted(refined):
            print(f"  {m}")
        print("  --- raw fields beyond refine surface ---")
        skip = {'INSEL', 'FBSEL', 'PWDEN', 'RSTEN', 'IDIV', 'FDIV'}
        for k in sorted(raw):
            if k not in skip:
                print(f"  {k} = {raw[k]}")


if __name__ == "__main__":
    main()
