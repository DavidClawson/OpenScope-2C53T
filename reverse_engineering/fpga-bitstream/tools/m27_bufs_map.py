#!/usr/bin/env python3
"""M27: map BUFS[n] -> LWT/LWB mux UNK selection -> entry-cell CLKx pip.

Discovery chain so far (M27):
  - CLOCK_LOC "<internal net>" BUFS[n] = CLK; is accepted (bracket syntax!)
    and programs the central source muxes (ttyp 81-84) plus an entry-cell
    CLKx pip selection (probe_M: db(7,0) CLK2 <- X02 for BUFS[0]).
  - Stock programs the SAME tile: R8C1_CLK2 = R8C1_W24 (OEM fabric signal).
  - UNK153-169 wires have no pip drivers anywhere: they are hardwired to
    entry-cell CLKx outputs (hypothesis H-UNK-HARDWIRE).

This script runs BUFS[0..7] variants of a fixed design and extracts, per n:
  - which LWT/LWB mux UNK gets selected (from the unpacked netlist assigns)
  - which non-LB-source CLKx pips got programmed outside the sink tiles
    (candidate entry points)
Writes work/oracle/probe_BUFS{n}.fs + _unpacked.v.

Usage: python3 m27_bufs_map.py [0..7|all]
"""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fuzz

PN = "GW1N-UV1P5QN48XFC7/I6"
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "work", "oracle")

V = """
module top(input wire clk, input wire d, output wire q0, output wire q1);
  wire n1;
  DFF a (.CLK(clk), .D(d), .Q(n1));
  DFF b (.CLK(n1), .D(d), .Q(q0));
  DFF c (.CLK(n1), .D(d), .Q(q1));
endmodule
"""
BASE_CST = 'IO_LOC "clk" 9;\nIO_LOC "d" 14;\n'


def analyze(txt):
    """Extract LW mux selections + non-default CLKx pip assigns."""
    lwt = re.findall(r"^assign \S+_(LWT\d|LWB\d) = (\S+);", txt, re.M)
    clks = []
    for m in re.finditer(r"^assign (R\d+C\d+)_(CLK\d) = `?(\S+?)`?;", txt, re.M):
        tile, clk, src = m.groups()
        if src in ("VCC", "VSS"):
            continue
        # entry candidates: sources that are NOT LB branches (LB = receiver
        # side fed by the LW distribution itself) and not the sink's own tile
        if re.match(r"R\d+C\d+_LB\d1$", src):
            continue
        clks.append((tile, clk, src))
    return lwt, clks


def run(n):
    cst = BASE_CST + f'CLOCK_LOC "n1" BUFS[{n}] = CLK;\n'
    try:
        fs, d = fuzz.synth(V, cst, PN)
    except RuntimeError as e:
        print(f"BUFS[{n}]: SYNTH FAILED")
        print(str(e)[-800:])
        return None
    os.makedirs(OUT, exist_ok=True)
    keep = os.path.join(OUT, f"probe_BUFS{n}.fs")
    with open(fs, "rb") as fi, open(keep, "wb") as fo:
        fo.write(fi.read())
    uv = os.path.join(OUT, f"probe_BUFS{n}_unpacked.v")
    r = subprocess.run(
        [os.path.join(HERE, "apicula", ".venv", "bin", "python"), "-m",
         "apycula.gowin_unpack", "-d", "GW1N-2", keep, "-o", uv],
        capture_output=True, text=True, cwd=os.path.join(HERE, "apicula"))
    if not os.path.exists(uv):
        print(f"BUFS[{n}]: unpack failed:", r.stdout[-300:], r.stderr[-300:])
        return None
    txt = open(uv).read()
    lwt, clks = analyze(txt)
    print(f"BUFS[{n}]: LWT/LWB mux selections: {lwt}")
    for tile, clk, src in clks:
        print(f"    entry-cand: {tile}_{clk} <- {src}")
    return uv


if __name__ == "__main__":
    which = sys.argv[1] if len(sys.argv) > 1 else "all"
    rng = range(8) if which == "all" else [int(which)]
    for n in rng:
        run(n)