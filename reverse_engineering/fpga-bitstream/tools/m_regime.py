#!/usr/bin/env python3
"""m_regime.py — trace the three cones behind the osc "23x regime" question
(osc: analysis_v120/trigger_regime_findings_2026-08-14.md Addendum 2).

Bench facts this must explain (2026-08-14/15):
  * our engine refreshes the read buffer only on a trigger (~2.7k "sample"
    cadence, 375 ms per cycle); stock's refreshes at ~26-45/s with NO triggers
  * stock's post-arm 0x03 status = 00 01 42 2E 2E; ours = 00 00 <sample-ish>
  * byte-exact wire replay of stock's config+arm does NOT flip the regime
    (guest-coldtrace-faithful, cold, quiet input)

Targets (all named by M8-M11, docs/06-progress-log.md):
  1. R4C13_LUT4_7  — generates GB40, the gated write clock of BSRAM_1/2
     (the only slow/gated storage in the fabric; cone contains the SPI rx)
  2. R4C13_LUT4_1  — generates GB10 (sibling gate in the same cell), role open
  3. R13C20_OBUF_A — DRDY output pad (= MCU PC0): what asserts data-ready
  4. R19C5_IOBUF_B — SPI SO: the shared readout mux; which selects pick the
     BSRAM / response source (the 0x03 byte1 "armed" flag should live nearby)

Method: recursive backward driver-tree print with LUT INIT equations.
Clock/CE ports are annotated but not descended by default (the clock tree is
M10/M11's solved ground). High-fanout nets are annotated with their fanout so
generic control (arm/run) is distinguishable from specific state.
"""
import os, sys
from collections import Counter

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from m_timebase import Netlist, lut_eqn, NET, norm, CONST

CLKISH_PORTS = {"CLK", "CE", "LSR", "CLKA", "CLKB", "CEA", "CEB",
                "RESETA", "RESETB", "OCEA", "OCEB", "WREA", "WREB",
                "BLKSELA0", "BLKSELA1", "BLKSELA2", "BLKSELB0", "BLKSELB1",
                "BLKSELB2"}


def build_fanout(nl):
    fo = Counter()
    for cell, pins in nl.inputs.items():
        for _, net in pins:
            fo[net] += 1
    for d, s in nl.assign.items():
        fo[s] += 1
    return fo


def trace(nl, fo, net, depth, seen, indent="", via_port=""):
    net = norm(net)
    tag = f"{indent}{via_port + ' <- ' if via_port else ''}{net}"
    if net in CONST:
        print(f"{tag} = {net}")
        return
    # walk routing to the driving cell
    hops = 0
    cur = net
    while hops < 40:
        k, d = nl.resolve(cur)
        if k is None:
            print(f"{tag}  [DANGLES at {cur}]")
            return
        if k == "cell":
            break
        cur = d
        hops += 1
    cell = d
    t = nl.type[cell]
    fostr = f" fanout={fo[net]}" if fo[net] > 3 else ""
    if (cell, net) in seen or depth <= 0:
        print(f"{tag} <- {t} {cell}{fostr}  [{'...' if depth <= 0 else 'SEEN'}]")
        return
    seen.add((cell, net))
    extra = ""
    if t == "LUT4" and cell in nl.init:
        extra = f"  INIT={nl.init[cell]:#06x} => {lut_eqn(nl.init[cell])}"
    print(f"{tag} <- {t} {cell}{fostr}{extra}")
    if t in ("IBUF", "IOBUF"):
        pad = nl.ports[cell].get("I") or nl.ports[cell].get("IO", "?")
        print(f"{indent}    PAD {pad}")
        return
    if t == "BSRAM":
        print(f"{indent}    [BSRAM output — stop]")
        return
    for port, src in nl.inputs.get(cell, []):
        if port in CLKISH_PORTS:
            k2, d2 = nl.resolve(src)
            print(f"{indent}    ({port} <- {src}  [clk/ce, not descended])")
            continue
        trace(nl, fo, src, depth - 1, seen, indent + "    ", port)


def main():
    nl = Netlist(NET)
    fo = build_fanout(nl)

    def cone_of_cell(cell, label, depth):
        print(f"\n{'='*74}\n{label}\n{'='*74}")
        t = nl.type.get(cell)
        if t is None:
            print(f"  cell {cell} not found")
            return
        extra = ""
        if t == "LUT4" and cell in nl.init:
            extra = f"  INIT={nl.init[cell]:#06x} => {lut_eqn(nl.init[cell])}"
        print(f"{t} {cell}{extra}")
        seen = set()
        for port, src in nl.inputs.get(cell, []):
            if port in CLKISH_PORTS:
                print(f"  ({port} <- {src}  [clk/ce, not descended])")
                continue
            trace(nl, fo, src, depth, seen, "  ", port)

    d = int(sys.argv[1]) if len(sys.argv) > 1 else 4
    cone_of_cell("R4C13_LUT4_7", "1. GB40 gate (BSRAM_1/2 write clock)", d)
    cone_of_cell("R4C13_LUT4_1", "2. GB10 gate (role open)", d)
    cone_of_cell("R13C20_OBUF_A", "3. DRDY pad driver (= MCU PC0)", d)
    cone_of_cell("R19C5_IOBUF_B", "4. SPI SO readout mux", d)


if __name__ == "__main__":
    main()
