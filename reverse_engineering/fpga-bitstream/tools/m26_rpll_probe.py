#!/usr/bin/env python3
"""M26 variant H/I: structural rPLL + INS_LOC-forced ghost-column sinks.

gw_sh refuses to SYNTHESIZE an rPLL (EX0312), but primitive instantiation
passes through synthesis (proven with DFF). The stock design's dcs usage
was triggered by rPLL outputs (P46A<-TRPLL0CLK0=F4), so reproducing that
topology is the most faithful way to ask the router: which dcs family does
it program for sinks in a ghost-phase column?

  H: sinks (4 DFFs, INS_LOC-proven tiles) clocked from rPLL CLKOUT (F4),
     in db col 11 (naming C12, phase p2, ghost SPINE30).
     dcs shows P46* => H1; P47* => H2.
  I: same, sinks in db col 10 (naming C11, phase p3, ghost SPINE31),
     clocked from CLKOUTD3 (F5) -- stock's F5 rode the GB20 spine chain,
     so this also tests whether the router prefers spines when real.

Usage: python3 m26_rpll_probe.py H|I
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
module top(input wire clk, input wire rst,
           input wire d1, input wire d2, input wire d3, input wire d4,
           output wire q1, output wire q2, output wire q3, output wire q4);
  wire f4, f5, f6, fp, lock;
  rPLL pll (.CLKIN(clk), .RESET(rst), .RESET_P(rst), .CLKFB(f4),
            .CLKOUT(f4), .LOCK(lock), .CLKOUTP(fp),
            .CLKOUTD(f6), .CLKOUTD3(f5));
  DFF s1 (.CLK(%CLK%), .D(d1), .Q(q1));
  DFF s2 (.CLK(%CLK%), .D(d2), .Q(q2));
  DFF s3 (.CLK(%CLK%), .D(d3), .Q(q3));
  DFF s4 (.CLK(%CLK%), .D(d4), .Q(q4));
endmodule
"""

# H: CLKOUT (F4), sinks db col 11 = naming C12, rows 12/14/16/18
CH = ('IO_LOC "clk" 9;\nIO_LOC "rst" 10;\n'
      'IO_LOC "d1" 14;\nIO_LOC "d2" 15;\nIO_LOC "d3" 23;\nIO_LOC "d4" 24;\n'
      'INS_LOC "s1" R12C12;\nINS_LOC "s2" R14C12;\n'
      'INS_LOC "s3" R16C12;\nINS_LOC "s4" R18C12;\n')
# I: CLKOUTD3 (F5), sinks db col 10 = naming C11
CI = ('IO_LOC "clk" 9;\nIO_LOC "rst" 10;\n'
      'IO_LOC "d1" 14;\nIO_LOC "d2" 15;\nIO_LOC "d3" 23;\nIO_LOC "d4" 24;\n'
      'INS_LOC "s1" R12C11;\nINS_LOC "s2" R14C11;\n'
      'INS_LOC "s3" R16C11;\nINS_LOC "s4" R18C11;\n')


def run(variant):
    clknet = "f4" if variant == "H" else "f5"
    v = V.replace("%CLK%", clknet)
    cst = CH if variant == "H" else CI
    try:
        fs, d = fuzz.synth(v, cst, PN)
    except RuntimeError as e:
        print(f"variant {variant}: SYNTH FAILED")
        print(str(e)[-1500:])
        return None
    print(f"variant {variant}: fs ok ({d})")
    os.makedirs(OUT, exist_ok=True)
    keep = os.path.join(OUT, f"probe_{variant}.fs")
    with open(fs, "rb") as fi, open(keep, "wb") as fo:
        fo.write(fi.read())
    log = os.path.join(d, "impl", "pnr", "project.log")
    if os.path.exists(log):
        warns = [l.strip() for l in open(log)
                 if "can't be placed" in l or "CT10" in l or "CT20" in l]
        for w in warns[:6]:
            print("  pnr:", w)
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
    # rPLL placed?
    pll = re.findall(r'^rPLL (\S+) \(', txt, re.M)
    print(f"  rPLL instances: {pll}")
    # THE observation
    dcs = [(dd, ss) for dd, ss in
           re.findall(r"^assign (\S+_P[34][67][A-D]) = `?(\S+?)`?;", txt, re.M)
           if ss not in ("VCC", "VSS")]
    print(f"  dcs assigns with drivers: {len(dcs)}")
    for dd, ss in dcs[:14]:
        print(f"      {dd} <- {ss}")
    gt = sorted(set(re.findall(r"^`define (R\d+C\d+_GT\d0) (\S+)$", txt, re.M)))
    print(f"  GT joins: {len(gt)}")
    for dd, ss in gt[:16]:
        print(f"      {dd} = {ss}")
    bd = sorted(set(re.findall(r"^`define (R\d+C\d+_(?:BLBDCLK\d|BDCLK\d)) (\S+)$",
                              txt, re.M)))
    print(f"  BDCLK defines: {len(bd)}")
    for dd, ss in bd[:8]:
        print(f"      {dd} = {ss}")
    # user-flop placement via OBUF back-trace
    alias = {}
    for m in re.finditer(r'^`define (\S+) (\S+)$', txt, re.M):
        alias[m.group(1)] = m.group(2)
    def resolve(w, seen=0):
        while w in alias and seen < 64:
            w = alias[w]; seen += 1
        return w.lstrip('`')
    drv = {}
    for m in re.finditer(r'^assign `?(\S+?)`? = `?(\S+?)`?;', txt, re.M):
        drv.setdefault(resolve(m.group(1)), set()).add(resolve(m.group(2)))
    prim_drv = {}
    for m in re.finditer(r'^(DFF\S*) (\S+) \(\n(.*?)\n\);', txt, re.M | re.S):
        typ, name, body = m.groups()
        pp = dict(re.findall(r'\.(\w+)\((\w+)\)', body))
        if 'Q' in pp:
            prim_drv.setdefault(resolve(pp['Q']), set()).add((typ, name))
    for m in re.finditer(r'^OBUF (\S+) \(\n(.*?)\n\);', txt, re.M | re.S):
        pp = dict(re.findall(r'\.(\w+)\((\w+)\)', m.group(2)))
        cur = resolve(pp.get('I', ''))
        for _ in range(25):
            pd = prim_drv.get(cur)
            if pd:
                print(f"  {m.group(1)} <- {sorted(pd)}")
                break
            srcs = drv.get(cur, set())
            if not srcs:
                break
            cur = resolve(sorted(srcs)[0])
    return uv


if __name__ == "__main__":
    which = sys.argv[1] if len(sys.argv) > 1 else "H"
    sys.exit(0 if run(which) else 1)