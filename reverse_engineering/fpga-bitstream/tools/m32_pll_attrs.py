#!/usr/bin/env python3
"""M32: PLL-input attribution — the stock rPLL carries ZERO design config.

Context (M20): the PLL tile's CLKIN/CLKFB fabric input muxes carry ZERO
programmed bits, and tile (0,0) has 98 set bits of which 79 were explained by
exact pip matches; M20 left ~19 bits as "the PLL attribute fuse region the
incomplete ttyp-50 attr tables cannot name". M30 found codes 107/108 absent
from attrids.pll_attrids and that parse_attrvals collapses unknown codes under
the '' key (last value wins).

This tool decodes the full attribute stream of tile (0,0) with:
  - a local get_attr_name patch: unknown codes get unique CODE{n} names
    (fixes the ''-collapse defect inside this script only), and
  - pll_attrs_refine captured at the raw layer so (code, value) pairs are
    visible before the vendored renames.
plus:
  [4] full bit census of tile (0,0) (attrs vs pips vs leftover),
  [5] differential vs three independent probe bitstreams (boilerplate test),
  [6] PLL-family spine/dcs selections, stock vs probe (design-specific test).

Findings (see docs/06-progress-log.md M32): the ONLY PLL attrs set are
PLLREG0=3/CODE107=3/CODE108=3 — regulator trims IDENTICAL in every probe
bitstream (always-on boilerplate). No IDIV/FBDIV/ODIV/BYPASS/INSEL fuses.
The emitted rPLL instance is a chipdb artifact (every design emits it). Yet
the stock routes PLL outputs to the acquisition clock domains (design-specific
spine selections; probes route none). Conclusion: stock rPLL ran on a
dedicated hardwired input + power-on defaults (HYPOTHESIS H-PLL-OSC); the
custom bitstream should configure any PLL explicitly or avoid it.

Usage: apicula/.venv/bin/python3 m32_pll_attrs.py
"""
import importlib.resources
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "apicula"))

from apycula.bslib import read_bitstream
import apycula.chipdb as chipdb
import apycula.gowin_unpack as gu
from apycula import attrids

FS = os.path.join(HERE, "..", "work", "stock", "scope.fs")

# --- patch get_attr_name: unique names for unknown codes (no ''-collapse) ---
_orig_gan = gu.get_attr_name
_unknowns = []


def _gan(attrname_table, code, tableName):
    for name, cod in attrname_table.items():
        if cod == code:
            return name
    _unknowns.append((tableName, code))
    return f"CODE{code}"


gu.get_attr_name = _gan

# --- capture raw (attr,val) pairs before pll_attrs_refine renames them ---
_raw_attrs = []
_orig_refine = gu.pll_attrs_refine


def _refine(in_attrs):
    _raw_attrs.append(dict(in_attrs))
    return _orig_refine(in_attrs)


gu.pll_attrs_refine = _refine


def main():
    bitmap, _, _, extra_slots = read_bitstream(FS)
    with importlib.resources.path("apycula", "GW1N-2.msgpack.xz") as path:
        db = chipdb.load_chipdb(path)
    bm = chipdb.tile_bitmap(db, bitmap)
    tile = bm[(0, 0)]

    # minimal globals parse_tile_ needs for the PLL branch
    gu._device = "GW1N-2"
    gu._pinout = db.pinout["GW1N-2"][gu._packages["GW1N-2"]]

    bels, pips, clock_pips = gu.parse_tile_(db, 0, 0, tile, bm, noiostd=False)

    print("=== [1] RPLLA bel modes (refined) ===")
    for name, modes in bels.items():
        if name.startswith("RPLL"):
            for m in sorted(modes):
                print(f"  {name}: {m}")
    print()
    print("=== [2] raw PLL attr dict (captured pre-refine) ===")
    for d in _raw_attrs:
        for k in sorted(d, key=str):
            print(f"  {k} = {d[k]}")
    print()
    print("=== [3] unknown codes seen ===")
    seen = set()
    for t, c in _unknowns:
        if (t, c) not in seen:
            seen.add((t, c))
            print(f"  table={t} code={c}")
    if not seen:
        print("  (none)")

    # ---- [4] full bit census of tile (0,0) ----
    t = db[(0, 0)]
    set_bits = {(r, c) for r in range(len(tile))
                for c in range(len(tile[0])) if tile[r][c] == 1}
    logic = db.rev_logicinfo("PLL")
    fuse = db.shortval[50]["PLL"]
    attr_bits = set()
    cand = {av: b for av, b in fuse.items()
            if all(x >= 0 for x in av) and b.issubset(set_bits)}
    for av, bits in cand.items():
        if all(bits == bt or not bits.issubset(bt) for bt in cand.values()):
            attr_bits |= bits
    pip_bits = set()
    for dest, srcs in list(t.pips.items()) + list((t.clock_pips or {}).items()):
        union = set().union(*srcs.values())
        pip_bits |= {(r, c) for r, c in union if tile[r][c] == 1}
    leftover = set_bits - attr_bits - pip_bits
    print()
    print(f"=== [4] tile (0,0) census: {len(set_bits)} set bits ===")
    print(f"  attr-region: {len(attr_bits)} | pip-region: {len(pip_bits)}"
          f" | leftover: {len(leftover)} at {sorted(leftover)}")
    print("  (leftover rows 2-3 = CFG/GSR flags; col-4/5 bits are always-on"
          " boilerplate -- see [5])")

    # ---- [5] differential vs probe bitstreams ----
    print()
    print("=== [5] probe differential (tile (0,0)) ===")
    probes = ["../work/oracle/probe_M.fs", "../work/oracle/probe_M_base.fs",
              "../work/oracle/probe_BUFS0.fs"]
    for p in probes:
        if not os.path.exists(p):
            continue
        pbm, _, _, _ = read_bitstream(p)
        ptile = chipdb.tile_bitmap(db, pbm)[(0, 0)]
        pset = {(r, c) for r in range(len(ptile))
                for c in range(len(ptile[0])) if ptile[r][c] == 1}
        same_attrs = (pset & {(11, 5), (13, 5), (25, 5)}) == {(11, 5), (13, 5), (25, 5)}
        print(f"  {os.path.basename(p):24s} set={len(pset):3d} "
              f"col5-trio-set={same_attrs} "
              f"attrs={_probe_attrs(db, ptile)}")

    # ---- [6] PLL-family clock_pip selections: stock vs probe ----
    print()
    print("=== [6] PLL-family spine/dcs selections (BUFS row) ===")
    for label, p in (("stock", FS),
                     ("probe", "../work/oracle/probe_M.fs")):
        if not os.path.exists(p):
            continue
        pbm, _, _, _ = read_bitstream(p)
        pbmap = chipdb.tile_bitmap(db, pbm)
        sels = []
        for (r, c) in [(9, 7), (9, 8), (9, 9), (9, 10), (9, 11), (9, 12)]:
            try:
                tt = db[(r, c)]
                ptile2 = pbmap[(r, c)]
            except KeyError:
                continue
            for dest, srcs in (tt.clock_pips or {}).items():
                union = set().union(*srcs.values())
                used = {(rr, cc) for rr, cc in union if ptile2[rr][cc] == 1}
                if not used:
                    continue
                for m in [s for s, b in srcs.items() if b == used and "PLL" in s]:
                    sels.append(f"({r},{c}) {dest} <- {m}")
        print(f"  {label}: {sels if sels else '(none)'}")


def _probe_attrs(db, ptile):
    """Decode PLL attrs of an arbitrary tile bitmap (for differentials)."""
    logic = db.rev_logicinfo("PLL")
    fuse = db.shortval[50]["PLL"]
    out = {}
    cand = {av: b for av, b in fuse.items()
            if all(x >= 0 for x in av) and b.issubset(
                {(r, c) for r in range(len(ptile))
                 for c in range(len(ptile[0])) if ptile[r][c] == 1})}
    for av, bits in cand.items():
        if all(bits == bt or not bits.issubset(bt) for bt in cand.values()):
            for idx in av:
                if idx > 0:
                    code, val = logic[idx]
                    name = next((n for n, c in attrids.pll_attrids.items()
                                 if c == code), f"CODE{code}")
                    out[name] = val
    return out


if __name__ == "__main__":
    main()
