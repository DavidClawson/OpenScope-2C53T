#!/usr/bin/env python3
"""m_simpolicy.py — dead-net policy + instrumented sim (the M14 harness step).

Builds on m_cone.py: for an observable cone, classify every dead (undriven)
net and emit a *policy* the testbench applies with `force`:

  - clock infra (GB/CLK/SPINE/...): NOT policy'd — the harness force-drives
    GB taps per experiment (that is the clock-domain mechanism, M10/M11).
  - LB (LW branch feeding LSR set/reset): tie 0 = inactive. DOCUMENTED
    COMPROMISE: the LW segment network is undecoded (M13), so set/reset
    lines tied here are *assumed* inactive. Any conclusion that depends on
    an async set/reset pulse is invalid until LW decode lands.
  - everything else dead in the cone: tie x (explicit unknown) so floating
    inputs contaminate visibly instead of reading as 0/z by accident.

Then runs the M11-refuted experiment with the policy applied: sweep which GB
spine index carries SPI SCLK by watching the R16C9 bit-counter advance during
real arm writes. Acceptance: counter Q0/Q1/Q2 toggle at exactly one index.

Usage:
  python3 m_simpolicy.py policy [--preset spi]     # write policy JSON + report
  python3 m_simpolicy.py build                     # compile vvp per GB index
  python3 m_simpolicy.py sweep                     # run + verdict table
"""
import json
import os
import re
import subprocess
import sys
from collections import defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import m_cone
from m_census import family, HERE

WORK = os.path.join(HERE, "..", "work", "stock")
NET = os.path.join(WORK, "scope_unpacked.v")
BUILD = os.path.join(WORK, "simpolicy")


def set_net(path):
    """Point the harness at a netlist variant (e.g. scope_unpacked_m15.v)."""
    global NET, BUILD
    NET = path
    stem = os.path.splitext(os.path.basename(path))[0]
    suffix = "" if stem == "scope_unpacked" else "_" + stem.replace("scope_unpacked", "")
    BUILD = os.path.join(WORK, "simpolicy" + suffix)
ARM_BUILD = os.path.join(WORK, "simarm")
IVERILOG = os.path.join(HERE, "oss-cad-suite", "bin", "iverilog")
VVP = os.path.join(HERE, "oss-cad-suite", "bin", "vvp")

ARM_WRITES = [(0x01, 0x08), (0x02, 0x03), (0x06, 0x00), (0x07, 0x00), (0x08, 0xAD)]
ARM_FLOP_QS = ["R13C8_Q4", "R14C8_Q2", "R15C9_Q0", "R15C9_Q2", "R14C9_Q3"]
PINS = dict(SCLK="R19C5_IA", SI="R19C18_IB", CSN="R19C18_IA",
            IOR1B="R1C20_IB", IOB7B="R19C7_IB")

CLOCK_FAMS = {"GB  (global clock tap)", "CLK (tile clock)", "CLKINFRA (clock tree)"}


def make_policy(preset):
    nl = m_cone.Netlist(NET)
    roots = m_cone.PRESETS[preset]
    cells, dead = nl.cone(roots)
    policy = {"preset": preset, "roots": roots, "tie0": [], "tiex": [],
              "clock_infra": [], "unclassified": []}
    for net in sorted(dead):
        fam = family(net)
        if fam in CLOCK_FAMS:
            policy["clock_infra"].append(net)
        elif fam.startswith("LB "):
            policy["tie0"].append(net)
        else:
            policy["tiex"].append(net)
    # sanity: every tie0 must feed only *_LSR* nets (async set/reset lines)
    for net in policy["tie0"]:
        cons = nl.consumers.get(net, [])
        bad = [c for c in cons
               if not (c[0] == "assign" and re.match(r"R\d+C\d+_LSR\d+$", c[1]))]
        if bad:
            policy["unclassified"].append((net, cons[:3]))
    return policy, cells, dead


def write_policy(preset):
    policy, cells, dead = make_policy(preset)
    path = os.path.join(WORK, f"policy_{preset}.json")
    with open(path, "w") as f:
        json.dump(policy, f, indent=1)
    print(f"cone '{preset}': {len(cells)} cells, {len(dead)} dead nets")
    print(f"  tie0 (LW→inactive): {len(policy['tie0'])}  {policy['tie0'][:6]}")
    print(f"  tiex (explicit unknown): {len(policy['tiex'])}")
    print(f"  clock infra (harness-forced): {len(policy['clock_infra'])}")
    if policy["unclassified"]:
        print("  WARNING unclassified tie0 with non-LSR consumers:")
        for net, cons in policy["unclassified"]:
            print(f"    {net} <- {cons}")
    print(f"wrote {path}")
    return path


def gb_groups(nl):
    """Group GB tap nets by spine index (same convention as m_spidomain)."""
    g = defaultdict(list)
    txt = open(NET).read()
    for net in set(re.findall(r"\b(R\d+C\d+_GB\d0)\b", txt)):
        m = re.search(r"_GB(\d)0$", net)
        if m:
            g[int(m.group(1))].append(net)
    return g


def gen_tb(idx, policy_path, tb_path):
    policy = json.load(open(policy_path))
    nl = m_cone.Netlist(NET)
    groups = gb_groups(nl)
    writelist = "".join(
        f"    wlist_a[{i}]=8'h{a:02x}; wlist_v[{i}]=8'h{v:02x};\n"
        for i, (a, v) in enumerate(ARM_WRITES))
    txt0 = open(NET).read()
    inputs = set(re.findall(r"^input (\S+);", txt0, re.M))
    outputs = set(re.findall(r"^output (\S+);", txt0, re.M))
    inouts = set(re.findall(r"^inout (\S+);", txt0, re.M))
    lines = []
    lines.append("`timescale 1ns/1ps\nmodule tb;")
    lines.append("  reg clk=0; always #5 clk=~clk;")
    # SPI pads idle at their protocol quiescent levels AT DECLARATION (not in
    # an initial block) so t=0 has no x->1 transitions racing the settles.
    for p in sorted(inputs):
        init = "1" if p in (PINS["SCLK"], PINS["CSN"]) else "0"
        lines.append(f"  reg {p} = {init};")
    for p in sorted(outputs):
        lines.append(f"  wire {p};")
    for p in sorted(inouts):
        lines.append(f"  wire {p};\n  pullup({p});")
    conn = ", ".join(f".{p}({p})" for p in sorted(nl.module_ports))
    lines.append(f"  top dut({conn});")
    # Two-phase clock bring-up (M15): at t=0 force EVERY GB tap to a quiet 0
    # (kills the x->1 force transient that used to posedge the feedback FFs
    # before constants settled — the Q=x-forever bug), let the combinational
    # cloud settle, THEN apply the real sources: candidate spine from the SCLK
    # pad, everything else from clk.
    all_gb = sorted(net for nets in groups.values() for net in nets)
    lines.append("  initial begin")
    for net in policy["tie0"]:
        lines.append(f"    force dut.{net} = 1'b0;")
    for net in policy["tiex"]:
        lines.append(f"    force dut.{net} = 1'bx;")
    for net in all_gb:
        lines.append(f"    force dut.{net} = 1'b0;")
    lines.append("    #100;")
    n_sclk = 0
    for gi, nets in sorted(groups.items()):
        src = "clk"
        if gi == idx and gi >= 0:
            src = PINS["SCLK"]
            n_sclk = len(nets)
        for net in sorted(nets):
            lines.append(f"    force dut.{net} = {src};")
    lines.append("  end")
    lines.append(f"""
  integer k;
  integer spi0_n=0, spi1_n=0, spi2_n=0;
  reg [7:0] wlist_a [0:4];
  reg [7:0] wlist_v [0:4];
  initial begin
{writelist}  end
  task spi_byte(input [7:0] b); integer i; begin
    for (i=7;i>=0;i=i-1) begin
      {PINS['SCLK']} = 0; {PINS['SI']} = b[i]; #100;
      {PINS['SCLK']} = 1; #100;
    end
  end endtask
  task spi_frame(input [7:0] a, input [7:0] v); begin
    {PINS['CSN']} = 0; #200; spi_byte(a); spi_byte(v); #200; {PINS['CSN']} = 1; #400;
  end endtask

  always @(dut.R16C9_Q0) spi0_n = spi0_n+1;
  always @(dut.R16C9_Q1) spi1_n = spi1_n+1;
  always @(dut.R16C9_Q2) spi2_n = spi2_n+1;
  task report(input [127:0] tag); begin
    $display("[%0s] spiCnt=%0d/%0d/%0d", tag, spi0_n, spi1_n, spi2_n);
    spi0_n=0; spi1_n=0; spi2_n=0;
  end endtask

  initial begin
    #2000;
    report("W0-idle");
    {PINS['IOR1B']} = 1; {PINS['IOB7B']} = 1;
    #30000;
    report("W1-pins");
    for (k=0;k<5;k=k+1) spi_frame(wlist_a[k], wlist_v[k]);
    #50000;
    report("W2-postspi");
    #50000;
    report("W3-late");
    $finish;
  end
endmodule
""")
    with open(tb_path, "w") as f:
        f.write("\n".join(lines))
    return n_sclk


def build(preset="spi"):
    os.makedirs(BUILD, exist_ok=True)
    policy_path = os.path.join(WORK, f"policy_{preset}.json")
    policy_path = write_policy(preset)   # always regenerate: netlist may change
    prims = os.path.join(ARM_BUILD, "prims_extra.v")
    cells = os.path.join(ARM_BUILD, "cells_sim_pruned.v")
    if not (os.path.exists(prims) and os.path.exists(cells)):
        print("primitives missing — run m_simarm.py build first")
        return 1
    rc = 0
    for idx in [-1] + list(range(8)):
        tb = os.path.join(BUILD, f"tb_pol{idx}.v")
        n = gen_tb(idx, policy_path, tb)
        out = os.path.join(BUILD, f"simpolicy{idx}.vvp")
        r = subprocess.run([IVERILOG, "-g2005", "-o", out, prims, cells, NET, tb],
                           capture_output=True, text=True)
        tag = "baseline" if idx < 0 else f"GB{idx}0 on SCLK ({n} taps)"
        print(f"  build idx={idx:2d}  {tag}  rc={r.returncode}")
        if r.returncode:
            print(r.stderr[-1200:])
            rc = r.returncode
    return rc


def run(idx):
    out = os.path.join(BUILD, f"simpolicy{idx}.vvp")
    r = subprocess.run([VVP, out], capture_output=True, text=True, cwd=BUILD)
    return [l for l in r.stdout.splitlines() if l.startswith("[")]


def _counts(lines):
    """Max nonzero spiCnt triple across all windows, or None."""
    best = None
    for l in lines:
        m = re.search(r"spiCnt=(\d+)/(\d+)/(\d+)", l)
        if m:
            t = tuple(int(x) for x in m.groups())
            if best is None or t > best:
                best = t
    return best


def sweep():
    print("M11-refuted experiment, WITH dead-net policy (LB→inactive, rest→x):")
    print("acceptance = R16C9 bit-counter Q0/Q1/Q2 advance at the SCLK spine index\n")
    results = {}
    for idx in [-1] + list(range(8)):
        lines = run(idx)
        results[idx] = lines
        tag = "baseline" if idx < 0 else f"GB{idx}0"
        for l in lines:
            print(f"--- {tag}: {l}")
    base = _counts(results.get(-1, [])) or (0, 0, 0)
    hit = []
    for idx in range(8):
        c = _counts(results.get(idx, []))
        if c and c != (0, 0, 0) and c != base:
            hit.append((idx, c))
    print("\nVERDICT:", f"counter advanced (beyond baseline {base}) at {hit}" if hit
          else f"counter never advanced beyond baseline {base} — "
               "policy insufficient or SCLK spine not in 0..7")


if __name__ == "__main__":
    args = sys.argv[1:]
    cmd = args[0] if args else "policy"
    # optional: --net <path> anywhere in argv
    if "--net" in args:
        i = args.index("--net")
        set_net(os.path.abspath(args[i + 1]))
        args = args[:i] + args[i + 2:]
        cmd = args[0] if args else "policy"
    if cmd == "policy":
        write_policy(args[1] if len(args) > 1 else "spi")
    elif cmd == "build":
        sys.exit(build())
    elif cmd == "sweep":
        sweep()
