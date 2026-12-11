#!/usr/bin/env python3
"""M45: pad census — every IO primitive in the stock image mapped to its
physical package position, with cone stats merged from m44.

Questions answered:
  - which instantiated IO sites are BONDED on the QFN48XF package table
    (and which are table-absent — cf. the known IOL5/CT1113 gap),
  - what special functions the table attaches (SSPI/JTAG/DONE/READY/GCLK/
    LPLL_T_FB/LPLL_C_FB...),
  - per-edge tally: the "top-edge 36-IBUF bus" vs ~10 bonded IOT positions,
  - merge of m44 cone stats (tiles/nodes/hot-tiles) where available.

Inputs: work/stock/scope_unpacked_m22_flat.v (instances),
        work/m44_sweep_stock.txt (cone stats, optional),
        chipdb pinout['GW1N-1P5C']['QFN48XF'] (authoritative locally).

Usage: tools/oss-cad-suite/py3bin/python3.11 tools/m45_pad_census.py
"""
import os
import re
import sys
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "apicula"))

from apycula.chipdb import load_chipdb, rc2tbrl_0

NETLIST = os.path.join(HERE, "..", "work", "stock", "scope_unpacked_m22_flat.v")
SWEEP = os.path.join(HERE, "..", "work", "m44_sweep_stock.txt")


def main():
    db = load_chipdb(os.path.join(HERE, "apicula", "apycula", "GW1N-2.msgpack.xz"))
    pkg_table = db.pinout["GW1N-1P5C"]["QFN48XF"]   # pin -> (site, [functions])
    site2pin = {}
    for pin, (site, funcs) in pkg_table.items():
        site2pin[site] = (pin, funcs)

    # cone stats from m44 sweep (if present)
    cones = {}
    if os.path.exists(SWEEP):
        for line in open(SWEEP):
            m = re.match(r"\s+(\S+)\s+(fwd|bwd) tiles=\s*(\d+) nodes=\s*(\d+).*?(TRUNC)?", line)
            if m:
                cones[m.group(1)] = {"dir": m.group(2), "tiles": int(m.group(3)),
                                     "nodes": int(m.group(4)),
                                     "trunc": bool(m.group(5))}

    # instances
    txt = open(NETLIST).read()
    rows = []
    for b in re.split(r"\n(?=[A-Z][A-Z0-9]+ \S+ \()", txt):
        m = re.match(r"([A-Z][A-Z0-9]+) (\S+) \(", b)
        if not m:
            continue
        t, n = m.groups()
        if t not in ("IBUF", "OBUF", "IOBUF", "ODDR", "ODDRC", "IDDR", "IDDRC"):
            continue
        mm = re.match(r"R(\d+)C(\d+)_(\w+?)_([AB])$", n)
        if not mm:
            rows.append((n, t, None, None, None, None, "?"))
            continue
        r, c, _mid, ab = int(mm.group(1)), int(mm.group(2)), mm.group(3), mm.group(4)
        row, col = r - 1, c - 1
        try:
            site = rc2tbrl_0(db, row, col, ab)     # e.g. 'IOT15A'
        except Exception:
            site = f"?({row},{col},{ab})"
        info = site2pin.get(site)
        if info:
            pin, funcs = info
            bonded = "Y"
            func = ",".join(funcs) if funcs else ""
        else:
            pin, func, bonded = "-", "", "N"
        cone = cones.get(n, {})
        rows.append((n, t, f"R{r}C{c}", site, pin, bonded, func, cone))

    # report
    hdr = f"{'instance':24s} {'type':6s} {'tile':7s} {'site':9s} {'pin':>4s} {'bnd':3s} {'func':22s} cone"
    print(hdr)
    print("-" * len(hdr))
    edges = defaultdict(lambda: [0, 0])
    for row in sorted(rows, key=lambda x: (x[3] or "~", str(x[4]))):
        n, t, tile, site, pin, bonded, func = row[:7]
        cone = row[7] if len(row) > 7 else {}
        cstr = (f"{cone.get('dir','?')[:1]}t={cone.get('tiles','-'):>3} "
                f"n={cone.get('nodes','-'):>4}" + (" TR" if cone.get("trunc") else "")) if cone else "-"
        print(f"{n:24s} {t:6s} {str(tile):7s} {str(site):9s} {str(pin):>4s} {bonded:3s} {func:22s} {cstr}")
        side = (site or "?")[:3]
        edges[side][0] += 1
        if bonded == "Y":
            edges[side][1] += 1

    print("\n=== per-edge tally (instantiated / bonded-on-package-table) ===")
    for side, (tot, bond) in sorted(edges.items()):
        print(f"  {side}: {tot} instantiated, {bond} bonded")
    print("\nnote: table-absent != definitely-unbonded (IOL5/CT1113 precedent: the")
    print("oscillator site IS used by the board but absent from this table).")


if __name__ == "__main__":
    main()
