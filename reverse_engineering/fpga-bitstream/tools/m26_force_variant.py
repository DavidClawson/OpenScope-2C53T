#!/usr/bin/env python3
"""M26: force the vendor router to enable a ghost-column secondary tap.

INS_LOC tile-name syntax is proven (m26_loc_syntax.py: 'INS_LOC "x" R12C11;'
places the primitive there). Strategy: pin TWO independent clock nets' sink
flops onto the SAME ghost-phase column, so one net takes the primary
(GT00/real-spine) chain and the other is forced onto the secondary
(GT10) -- whose spine is a ghost on these columns, so the router must fall
back to a dcs carrier (P46*/P47* on the right half). Read back which dcs
family gets programmed: P46* => H1 (p2->?6), P47* => H2 (swapped).

Variants:
  E: sinks in db col 11 (naming C12, phase p2, ghost SPINE30), rows spread;
     clkA = left GCLKT pin 9, clkB = right GCLKT pin 33 (IOR11A).
  F: same but sinks in db col 10 (naming C11, phase p3, ghost SPINE31).
  G: left-half mirror: sinks in db col 2 (naming C3, phase p3, ghost
     SPINE23 -> P37 family under H1); both clocks from left/top GCLKT pins.

Usage: python3 m26_force_variant.py E|F|G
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
module top(input wire clkA, input wire clkB, input wire d1, input wire d2,
           output wire qa, output wire qb, output wire qc, output wire qd);
  DFF fa (.CLK(clkA), .D(d1), .Q(qa));
  DFF fb (.CLK(clkA), .D(d1), .Q(qb));
  DFF fc (.CLK(clkB), .D(d2), .Q(qc));
  DFF fd (.CLK(clkB), .D(d2), .Q(qd));
endmodule
"""

COMMON = 'IO_LOC "clkA" 9;\nIO_LOC "clkB" 33;\nIO_LOC "d1" 14;\nIO_LOC "d2" 15;\n'
# E: db col 11 (naming C12), p2 ghost
CE = COMMON + ('INS_LOC "fa" R10C12;\nINS_LOC "fb" R12C12;\n'
               'INS_LOC "fc" R14C12;\nINS_LOC "fd" R16C12;\n')
# F: db col 10 (naming C11), p3 ghost
CF = COMMON + ('INS_LOC "fa" R10C11;\nINS_LOC "fb" R12C11;\n'
               'INS_LOC "fc" R14C11;\nINS_LOC "fd" R16C11;\n')
# G: left half, db col 2 (naming C3), p3 ghost SPINE23 -> P37 family.
# clkB moved to a top-edge GCLKT (pin 43, IOT14A) so the two nets enter
# from different sides and both must cross to the left ghost column.
CG = ('IO_LOC "clkA" 9;\nIO_LOC "clkB" 43;\nIO_LOC "d1" 14;\nIO_LOC "d2" 15;\n'
      'INS_LOC "fa" R10C3;\nINS_LOC "fb" R12C3;\n'
      'INS_LOC "fc" R14C3;\nINS_LOC "fd" R16C3;\n')


def run(variant):
    cst = {"E": CE, "F": CF, "G": CG}[variant]
    try:
        fs, d = fuzz.synth(V, cst, PN)
    except RuntimeError as e:
        print(f"variant {variant}: SYNTH FAILED")
        print(str(e)[-1500:])
        return None
    print(f"variant {variant}: fs ok")
    os.makedirs(OUT, exist_ok=True)
    keep = os.path.join(OUT, f"probe_{variant}.fs")
    with open(fs, "rb") as fi, open(keep, "wb") as fo:
        fo.write(fi.read())
    uv = os.path.join(OUT, f"probe_{variant}_unpacked.v")
    r = subprocess.run(
        [os.path.join(HERE, "apicula", ".venv", "bin", "python"), "-m",
         "apycula.gowin_unpack", "-d", "GW1N-2", keep, "-o", uv],
        capture_output=True, text=True, cwd=os.path.join(HERE, "apicula"))
    if not os.path.exists(uv):
        print("  unpack failed:", r.stdout[-400:], r.stderr[-400:])
        return None
    txt = open(uv).read()
    for line in r.stdout.splitlines():
        if line.startswith(("M22:", "M25")):
            print("  pipeline:", line)
    # placement sanity: where did the four flops land?
    for f in ("fa", "fb", "fc", "fd"):
        hits = [l for l in txt.splitlines()
                if re.match(r'^DFF\S* R\d+C\d+_', l)]
    placed = re.findall(r'^(DFF\S*) (R\d+C\d+)_DFF\w*_?0 \(', txt, re.M)
    # user flops are hard to isolate; instead check the four INS_LOC tiles
    for tile in ("R10C12", "R12C12", "R14C12", "R16C12",
                 "R10C11", "R12C11", "R14C11", "R16C11",
                 "R10C3", "R12C3", "R14C3", "R16C3"):
        n = len(re.findall(rf'^DFF\S* {tile}_DFF', txt, re.M))
        if n:
            print(f"  flops declared in {tile}: {n}")
    # THE observation: dcs assigns + GT10 joins + BUFS selections
    dcs = [(dd, ss) for dd, ss in
           re.findall(r"^assign (\S+_P[34][67][A-D]) = `?(\S+?)`?;", txt, re.M)
           if ss not in ("VCC", "VSS")]
    print(f"  dcs assigns with drivers: {len(dcs)}")
    for dd, ss in dcs[:12]:
        print(f"      {dd} <- {ss}")
    gt = sorted(set(re.findall(r"^`define (R\d+C\d+_GT\d0) (\S+)$", txt, re.M)))
    print(f"  GT joins: {len(gt)}")
    for dd, ss in gt[:16]:
        print(f"      {dd} = {ss}")
    # BDCLK injections (the other fallback mechanism)
    bd = sorted(set(re.findall(r"^`define (R\d+C\d+_BLBDCLK\d) (\S+)$", txt, re.M)))
    print(f"  BLBDCLK defines: {len(bd)}")
    for dd, ss in bd[:8]:
        print(f"      {dd} = {ss}")
    return uv


if __name__ == "__main__":
    which = sys.argv[1] if len(sys.argv) > 1 else "E"
    sys.exit(0 if run(which) else 1)