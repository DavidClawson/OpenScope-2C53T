#!/usr/bin/env python3
"""M24 feasibility probe: can gw_sh route a CLOCKED design for GW1N-2, and
what clock-tree structures does it write?

The stock ghost-column question (which P*B/spine feeds GT10 taps at columns
whose phase-spine is architecturally absent -- SPINE22/23/30/31 do not exist
on EITHER die of this family) needs ground truth. If the vendor tool will
place+route even a trivial posedge design for this part, then diff-fuzzing
(m4/fuzz methodology: one known clock, read back its fuse footprint) becomes
a viable decode campaign for the carrier question.

Runs inside the apicula venv with gowin-env.sh sourced.
Usage: python3 m24_clockroute_probe.py [variantA|variantB]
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

# Variant A: plain pin clock -> 8-bit counter (the simplest posedge design)
VA = """
module top(input wire clk, output reg [7:0] cnt);
    always @(posedge clk) cnt <= cnt + 8'd1;
endmodule
"""
CA = 'IO_LOC "clk" 9;\nIO_LOC "cnt[0]" 14;\nIO_LOC "cnt[7]" 15;\n'

# Variant B: fabric-generated (gated) clock, mimicking the stock LUT gate
# cluster -- tests whether gw_sh injects fabric logic onto the clock tree
VB = """
module top(input wire clk, input wire en, output reg [7:0] cnt);
    reg q = 0;
    always @(posedge clk) q <= en;
    wire gclk = q & en;              // LUT-style gate, like stock TRBDCLK*
    always @(posedge gclk) cnt <= cnt + 8'd1;
endmodule
"""
CB = ('IO_LOC "clk" 9;\nIO_LOC "en" 10;\nIO_LOC "cnt[0]" 14;\n'
      'IO_LOC "cnt[7]" 15;\n')


def probe(variant):
    v, c = (VA, CA) if variant == "A" else (VB, CB)
    try:
        fs, d = fuzz.synth(v, c, PN)
    except RuntimeError as e:
        print(f"variant {variant}: SYNTH FAILED")
        print(str(e)[-1200:])
        return None
    print(f"variant {variant}: fs ok -> {fs}")
    os.makedirs(OUT, exist_ok=True)
    uv = os.path.join(OUT, f"probe_{variant}_unpacked.v")
    r = subprocess.run(
        [os.path.join(HERE, "apicula", ".venv", "bin", "python"), "-m",
         "apycula.gowin_unpack", "-d", "GW1N-2", fs, "-o", uv],
        capture_output=True, text=True, cwd=os.path.join(HERE, "apicula"))
    if not os.path.exists(uv):
        print("  unpack failed:", r.stdout[-400:], r.stderr[-400:])
        return None
    txt = open(uv).read()
    pats = {
        "GT00 mux assigns": r"^assign \S*_GT00 =",
        "GT10 mux assigns": r"^assign \S*_GT10 =",
        "GBO<-GT pips": r"^assign \S*_GBO[01] = \S*_GT",
        "GB tap defines": r"^`define \S+_GB\d0 ",
        "spine drivers": r"^assign \S*_SPINE\d+ =",
        "BDCLK wires": r"\b\w*BDCLK\d+\b",
        "P*D dcs assigns": r"^assign \S+_P\d{2}[A-D] =",
        "PLL primitives": r"^rPLL|^PLLVR",
    }
    for label, pat in pats.items():
        hits = re.findall(pat, txt, re.M)
        uniq = sorted(set(h if isinstance(h, str) else str(h) for h in hits))
        print(f"  {label}: {len(uniq)}")
        for h in uniq[:6]:
            print(f"      {h.strip()}")
    # which pad/clock nets exist
    pads = sorted(set(re.findall(r"\bR\d+C\d+_(?:I[AB]|IA|IB)\b", txt)))[:6]
    print("  sample pad nets:", pads)
    print(f"  netlist: {uv} ({len(txt.splitlines())} lines)")
    return uv


if __name__ == "__main__":
    which = sys.argv[1] if len(sys.argv) > 1 else "A"
    sys.exit(0 if probe(which) else 1)