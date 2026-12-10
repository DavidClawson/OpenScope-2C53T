#!/usr/bin/env python3
"""m_utilization.py — stock-bitstream utilization / headroom report.

Parses an Apicula gowin_unpack netlist (default: m5/scope_unpacked.v) and
reports primitive counts against the GW1N-2 (GW1N-UV2) resource budget, i.e.
the fit report FNIRSI never gave us. Motivated by docs/design/
fpga_gateware_plan.md §8 in the osc repo: every trigger-engine sizing
decision depends on knowing stock's headroom.

Usage:
    python3 m_utilization.py [netlist.v] [--map]

Notes on accounting:
  * ALU primitives occupy LUT4 sites (carry-chain mode of the LUT).
  * RAM16SDP4 (distributed SSRAM) is counted as 4 LUT4 sites each. Gowin's
    docs are vague on whether the write port burns additional slice LUTs;
    at 2 instances the uncertainty is <0.4% and doesn't matter.
  * DL* latches occupy register sites just like DFF*.
  * MUX2 are the dedicated wide-function muxes between LUT pairs
    (MUX2_LUT5/6/7/8 sites); vendor fit reports do not count them against
    the LUT budget, so neither do we — reported separately.
  * FF budget: GW1N family registers 3 of every 4 slices, giving
    LUT:FF = 4:3 (GW1N-1 = 1152/864, GW1N-4 = 4608/3456), so GW1N-2 = 1728.
    Two project docs disagree (osc fpga_future.md says 2,016; this repo's
    CLAUDE.md says 2,304) — confirm from the GW1N datasheet when convenient;
    1728 is the conservative figure and stock fits under it regardless.
  * The rPLL is NOT emitted as a primitive by the current GW1N-2 chipdb
    (the known Apicula rPLL decode gap). We detect it indirectly from PLL
    clock-tap routing wires and say so, rather than reporting "no PLL".
"""

import argparse
import re
import sys
from collections import Counter, defaultdict
from pathlib import Path

DEFAULT_NETLIST = Path(__file__).parent / "m5" / "scope_unpacked.v"

# GW1N-2 / GW1N-UV2 budgets
LUT_BUDGET = 2304
FF_BUDGET = 1728          # see header note on the 1728/2016/2304 discrepancy
BSRAM_BLOCKS = 4          # 4 x 18 Kbit = 72 Kbit
BSRAM_KBIT = 72

VERILOG_KEYWORDS = {
    "module", "endmodule", "input", "output", "inout", "wire", "reg",
    "assign", "parameter", "localparam", "defparam", "specify",
    "endspecify", "always", "initial", "begin", "end", "generate",
    "endgenerate", "supply0", "supply1",
}

# instance line: TYPE [#(...)] name (   — apicula emits one per line
INST_RE = re.compile(r"^\s*([A-Za-z_][A-Za-z0-9_]*)\s+(?:#\s*\(.*?\)\s*)?([A-Za-z_][A-Za-z0-9_]*)\s*\(")
LOC_RE = re.compile(r"R(\d+)C(\d+)")

FF_TYPES = re.compile(r"^(DFF|DL)[A-Z]*$")   # DFFs + latches = register sites


def parse(netlist_path):
    counts = Counter()
    locs = defaultdict(list)          # type -> [(row, col, instname)]
    pll_wires = set()
    for line in open(netlist_path):
        if "PLL" in line:
            for m in re.finditer(r"[A-Za-z0-9_]*PLL[A-Za-z0-9_]*", line):
                pll_wires.add(m.group(0))
        m = INST_RE.match(line)
        if not m:
            continue
        itype, iname = m.groups()
        if itype in VERILOG_KEYWORDS:
            continue
        counts[itype] += 1
        lm = LOC_RE.search(iname)
        locs[itype].append((int(lm.group(1)) if lm else None,
                            int(lm.group(2)) if lm else None, iname))
    return counts, locs, pll_wires


def bar(used, budget, width=30):
    n = min(width, round(width * used / budget)) if budget else 0
    return "[" + "#" * n + "." * (width - n) + "]"


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("netlist", nargs="?", default=str(DEFAULT_NETLIST))
    ap.add_argument("--map", action="store_true",
                    help="print a row/col density map of LUT+FF sites")
    args = ap.parse_args()

    path = Path(args.netlist)
    if not path.exists():
        sys.exit(f"netlist not found: {path}")

    counts, locs, pll_wires = parse(path)

    luts = counts.get("LUT4", 0) + sum(counts.get(f"LUT{i}", 0) for i in (1, 2, 3))
    alus = counts.get("ALU", 0)
    ssram = counts.get("RAM16SDP4", 0) + counts.get("RAM16S4", 0)
    lut_sites = luts + alus + 4 * ssram

    ff_types = {t: c for t, c in counts.items() if FF_TYPES.match(t)}
    ff_sites = sum(ff_types.values())

    bsram = counts.get("BSRAM", 0)
    iddr = counts.get("IDDR", 0) + counts.get("IDDRC", 0)
    oddr = counts.get("ODDR", 0) + counts.get("ODDRC", 0)
    ibuf, obuf, iobuf = (counts.get(k, 0) for k in ("IBUF", "OBUF", "IOBUF"))
    mux2 = counts.get("MUX2", 0)

    print(f"Stock bitstream utilization — {path.name}")
    print(f"Target: Gowin GW1N-UV2 (GW1N-2): {LUT_BUDGET} LUT4, "
          f"{FF_BUDGET} FF, {BSRAM_BLOCKS}x18Kbit BSRAM, 1 rPLL, no DSP")
    print("=" * 72)

    print(f"\nLUT4 sites   {lut_sites:5d} / {LUT_BUDGET}  "
          f"{bar(lut_sites, LUT_BUDGET)} {100*lut_sites/LUT_BUDGET:5.1f}%")
    print(f"  as LUT4          {luts:5d}")
    print(f"  as ALU (carry)   {alus:5d}")
    if ssram:
        print(f"  as SSRAM         {4*ssram:5d}  ({ssram} x RAM16SDP4 @ 4 sites)")
    print(f"  headroom         {LUT_BUDGET - lut_sites:5d} LUT4 sites")

    print(f"\nFF sites     {ff_sites:5d} / {FF_BUDGET}  "
          f"{bar(ff_sites, FF_BUDGET)} {100*ff_sites/FF_BUDGET:5.1f}%")
    for t in sorted(ff_types, key=ff_types.get, reverse=True):
        print(f"  {t:<16} {ff_types[t]:5d}")
    print(f"  headroom         {FF_BUDGET - ff_sites:5d} FF sites")

    print(f"\nBSRAM        {bsram:5d} / {BSRAM_BLOCKS} blocks "
          f"({bsram*BSRAM_KBIT//BSRAM_BLOCKS}/{BSRAM_KBIT} Kbit)"
          + ("   ** ALL BLOCKS IN USE — zero BSRAM headroom **"
             if bsram >= BSRAM_BLOCKS else ""))
    for _, _, name in sorted(locs.get("BSRAM", [])):
        print(f"  {name}")

    print(f"\nWide muxes (MUX2, not counted vs LUT budget): {mux2}")

    print(f"\nI/O          {ibuf + obuf + iobuf:5d} pads "
          f"(IBUF {ibuf}, OBUF {obuf}, IOBUF {iobuf})")
    print(f"DDR I/O      IDDR {iddr}, ODDR {oddr}"
          + ("   ** DDR input capture CONFIRMED **" if iddr else ""))
    for t in ("IDDRC", "IDDR", "ODDRC", "ODDR"):
        for r, c, name in sorted(x for x in locs.get(t, []) if x[0] is not None):
            print(f"  {t:<6} R{r}C{c}  ({name})")

    if pll_wires:
        print(f"\nrPLL: primitive NOT decoded by chipdb (known Apicula gap), but "
              f"{len(pll_wires)} PLL routing wire(s) present => PLL is in use:")
        for w in sorted(pll_wires)[:8]:
            print(f"  {w}")
    else:
        print("\nrPLL: no primitive and no PLL routing wires found")

    other = {t: c for t, c in counts.items()
             if t not in {"LUT1", "LUT2", "LUT3", "LUT4", "ALU", "MUX2", "BSRAM",
                          "IBUF", "OBUF", "IOBUF", "IDDR", "IDDRC", "ODDR",
                          "ODDRC", "RAM16SDP4", "RAM16S4"}
             and not FF_TYPES.match(t)}
    if other:
        print("\nOther primitives:")
        for t in sorted(other, key=other.get, reverse=True):
            print(f"  {t:<16} {other[t]:5d}")

    if args.map:
        density = Counter()
        for t, lst in locs.items():
            if t.startswith("LUT") or t == "ALU" or FF_TYPES.match(t):
                for r, c, _ in lst:
                    if r is not None:
                        density[(r, c)] += 1
        rows = sorted({r for r, _ in density})
        cols = sorted({c for _, c in density})
        print("\nLUT+FF density map (instances per tile):")
        print("     " + "".join(f"{c:4d}" for c in cols))
        for r in rows:
            print(f"R{r:<3d} " + "".join(
                f"{density.get((r, c), 0) or '.':>4}" for c in cols))


if __name__ == "__main__":
    main()
