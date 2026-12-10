#!/usr/bin/env python3
"""M26 variants J/K: fabric-gated clock (variant-B mechanism) + INS_LOC-forced
sinks in ghost-phase columns.

Variant B proved the router injects a fabric-generated clock via the
boundary-tile BDCLK mechanism when sinks need it. Here the sinks are HARD
PLACED (INS_LOC, tile-name syntax proven) inside ghost columns, so the
router must feed them from that column's network -- secondary tap included
if that's what the hardwired geometry offers. Read back which dcs bank
(P36/P37 left, P46/P47 right) gets a source-selection fuse.

  J: sinks in db col 2  (naming C3,  phase p3, ghost SPINE23)
  K: sinks in db col 11 (naming C12, phase p2, ghost SPINE30)

Usage: python3 m26_gate_probe.py J|K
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
module top(input wire clk, input wire en, input wire d,
           output wire q0, output wire q1, output wire q2, output wire q3);
  wire qq, gclk;
  DFF qf (.CLK(clk), .D(en), .Q(qq));
  LUT4 g (.I0(qq), .I1(en), .I2(qq), .I3(en), .F(gclk));
  defparam g.INIT = 16'h8888;   // (I0&I1)|(I2&I3) == qq&en
  DFF s0 (.CLK(gclk), .D(d), .Q(q0));
  DFF s1 (.CLK(gclk), .D(d), .Q(q1));
  DFF s2 (.CLK(gclk), .D(d), .Q(q2));
  DFF s3 (.CLK(gclk), .D(d), .Q(q3));
endmodule
"""

CJ = ('IO_LOC "clk" 9;\nIO_LOC "en" 10;\nIO_LOC "d" 14;\n'
      'INS_LOC "s0" R12C3;\nINS_LOC "s1" R14C3;\n'
      'INS_LOC "s2" R16C3;\nINS_LOC "s3" R18C3;\n')
CK = ('IO_LOC "clk" 9;\nIO_LOC "en" 10;\nIO_LOC "d" 14;\n'
      'INS_LOC "s0" R12C12;\nINS_LOC "s1" R14C12;\n'
      'INS_LOC "s2" R16C12;\nINS_LOC "s3" R18C12;\n')


def run(variant):
    cst = CJ if variant == "J" else CK
    try:
        fs, d = fuzz.synth(V, cst, PN)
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
        for l in open(log):
            if "can't be placed" in l or "CT109" in l:
                print("  pnr:", l.strip())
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
    print("  sink placement:")
    for m in re.finditer(r'^OBUF (\S+) \(\n(.*?)\n\);', txt, re.M | re.S):
        pp = dict(re.findall(r'\.(\w+)\((\w+)\)', m.group(2)))
        cur = resolve(pp.get('I', ''))
        for _ in range(25):
            pd = prim_drv.get(cur)
            if pd:
                print(f"      {m.group(1)} <- {sorted(pd)}")
                break
            srcs = drv.get(cur, set())
            if not srcs:
                break
            cur = resolve(sorted(srcs)[0])
    # observations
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
    bd = sorted(set(re.findall(r"^`define (R\d+C\d+_\w*BDCLK\w*) (\S+)$", txt, re.M)))
    print(f"  BDCLK defines: {len(bd)}")
    for dd, ss in bd[:10]:
        print(f"      {dd} = {ss}")
    return uv


if __name__ == "__main__":
    which = sys.argv[1] if len(sys.argv) > 1 else "J"
    sys.exit(0 if run(which) else 1)