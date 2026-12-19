#!/usr/bin/env python3
"""M26: H1-vs-H2 discriminator for the M25 ghost-column dcs fallback.

Question: is the phase->dcs-family assignment p2->P?6, p3->P?7 (H1) or
swapped (H2)? Static analysis of the stock bitstream cannot discriminate
(both fit every fuse; see M25 log entry). The oracle can: route a design
whose clocked sinks are FORCED onto ghost-phase columns and read back
which dcs family the vendor router programs.

Geometry (pinout + phase rule, both verified):
  - IOR{n} pins map to tile R{n}C{cols} = db col 19 (rightmost).
  - db col 19 phase: right half, pair = [3,2,1,0][(19-10)%4] = 2 -> p2.
    GT00 -> SPINE26 (real), GT10 -> SPINE30 (GHOST, 30%8=6).
  - So any secondary-tap enable at the rightmost column is a p2-phase
    ghost case: P46* programmed => H1; P47* programmed => H2.
  - pin 33 (IOR11A, GCLKT_2) is a clock-capable pad ON the right edge:
    a second clock domain can enter right next to the ghost column.

Variants:
  C: two independent pin clocks (left GCLKT pin 9 + right GCLKT pin 33),
     sink flops spread over right-edge IOR pins (rows 1,11,13,15,17) plus
     a few bottom IOB pins. Two domains maximize the chance the router
     needs a SECOND network in the right-edge columns.
  D: baseline -- identical sink count but all constrained to LEFT/bottom
     pins. Bit-diff C vs D isolates fuses programmed purely for the
     right-edge sinks.

Runs inside the apicula venv with gowin-env.sh sourced.
Usage: python3 m26_h1h2_probe.py C|D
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

VC = """
module top(input wire clk, input wire clk2,
           output reg [3:0] cntA, output reg [3:0] cntB);
    always @(posedge clk)  cntA <= cntA + 4'd1;
    always @(posedge clk2) cntB <= cntB + 4'd1;
endmodule
"""
# clk -> pin 9  (IOL12A GCLKT_6, left edge)
# clk2 -> pin 33 (IOR11A GCLKT_2, right edge, tile R11C20 = db col 19)
# sinks: cntA on right-edge rows 1,11,13,15,17 (IOR pins); cntB on the
# complementary IOR pins + two bottom IOB pins.
CC = """
IO_LOC "clk" 9;
IO_LOC "clk2" 33;
IO_LOC "cntA[0]" 26;
IO_LOC "cntA[1]" 28;
IO_LOC "cntA[2]" 31;
IO_LOC "cntA[3]" 35;
IO_LOC "cntB[0]" 27;
IO_LOC "cntB[1]" 29;
IO_LOC "cntB[2]" 32;
IO_LOC "cntB[3]" 36;
"""

# D: same design shape, sinks pulled to the LEFT edge instead (pin 9 is
# taken by clk, so clk2 moves to another left GCLKT and sinks go to
# IOL/IOL-adjacent + bottom pins).
VD = VC
CD = """
IO_LOC "clk" 9;
IO_LOC "clk2" 4;
IO_LOC "cntA[0]" 7;
IO_LOC "cntA[1]" 8;
IO_LOC "cntA[2]" 11;
IO_LOC "cntA[3]" 12;
IO_LOC "cntB[0]" 14;
IO_LOC "cntB[1]" 15;
IO_LOC "cntB[2]" 23;
IO_LOC "cntB[3]" 24;
"""


def run(variant):
    v, c = (VC, CC) if variant == "C" else (VD, CD)
    try:
        fs, d = fuzz.synth(v, c, PN)
    except RuntimeError as e:
        print(f"variant {variant}: SYNTH FAILED")
        print(str(e)[-1500:])
        return None
    print(f"variant {variant}: fs ok -> {fs}")
    keep = os.path.join(OUT, f"probe_{variant}.fs")
    os.makedirs(OUT, exist_ok=True)
    with open(fs, "rb") as fi, open(keep, "wb") as fo:
        fo.write(fi.read())
    uv = os.path.join(OUT, f"probe_{variant}_unpacked.v")
    r = subprocess.run(
        [os.path.join(HERE, "apicula", ".venv", "bin", "python"), "-m",
         "apycula.gowin_unpack", "-d", "GW1N-2", keep, "-o", uv],
        capture_output=True, text=True, cwd=os.path.join(HERE, "apicula"))
    if not os.path.exists(uv):
        print("  unpack failed:", r.stdout[-500:], r.stderr[-500:])
        return None
    txt = open(uv).read()
    print(f"  netlist: {uv} ({len(txt.splitlines())} lines)")
    # M25 pipeline prints (fallback joins would fire here if oracle used dcs)
    for line in r.stdout.splitlines():
        if line.startswith(("M22:", "M25")):
            print("  pipeline:", line)
    # raw dcs activity: any P?6?/P?7? wire with a non-rail assign
    dcs = re.findall(r"^assign (\S+_P[34][67][A-D]) = `?(\S+?)`?;", txt, re.M)
    dcs = [(d, s) for d, s in dcs if s not in ("VCC", "VSS")]
    print(f"  dcs (P?6?/P?7?) assigns with drivers: {len(dcs)}")
    for d, s in dcs[:12]:
        print(f"      {d} <- {s}")
    # GT10-related defines/joins (M22 phase-rule spine joins)
    gt = sorted(set(re.findall(r"^`define (R\d+C\d+_GT10) (\S+)$", txt, re.M)))
    print(f"  GT10 defines: {len(gt)}")
    for d, s in gt[:12]:
        print(f"      {d} = {s}")
    # where did the sinks land? find OBUFF/OBUF instances on the right column
    pads = sorted(set(re.findall(r"\bR\d+C20_O[AB]\b", txt)))
    print(f"  right-edge (C20) output pads seen: {pads[:8]}")
    return uv


if __name__ == "__main__":
    which = sys.argv[1] if len(sys.argv) > 1 else "C"
    sys.exit(0 if run(which) else 1)