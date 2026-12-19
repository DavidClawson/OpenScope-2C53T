#!/usr/bin/env python3
"""m_spidomain.py — find which global clock spine carries SPI SCLK, in sim.

Background (progress log M10): SPI SCLK is not ordinary routing. The pad
`R19C5_IA` drives dedicated clock input BLBDCLK3, which drives SPINE16/24 — it
is a global clock. Every sim in this project (m_simarm, m_capture) force-drives
*every* `R*C*_GB{n}0` tap from one common `clk`, which overwrites SCLK's own
spine with the capture clock. That is why "the SPI address decode is not
simulable" and why m_capture needs `+force_arm` to get an armed engine.

The fix needs one fact we do not have: which GB index SCLK's spine lands on.
The `GBOx -> GB{n}0` hop is hard wiring, not a pip, so it is absent from the
netlist, and apycula._clock_data has no GW1N-2 entry to supply it.

So measure it instead of deriving it. For each candidate index N in 0..7, build
a testbench that drives `R*C*_GB{N}0` from the SCLK pad and every other GB tap
from `clk`, then perform the five real arm writes (0108 0203 0600 0700 08AD)
with IOR1B/IOB7B held — with NO `+force_arm`. Exactly one N should let the
writes reach the arm flops. That N is both the answer and a validation of the
whole SPI model, because a known-good outcome already exists (the forced-arm
result from m_capture).

A negative sweep is informative too: it would mean SCLK's spine is not among
the taps this design uses, or that the shift register also needs a second
domain, and the mapping has to come from the Gowin EDA oracle instead.

Usage:
  python3 m_spidomain.py build          # compile one .vvp per candidate
  python3 m_spidomain.py sweep          # run all candidates + baseline
  python3 m_spidomain.py run N ["+extra plusargs"]
"""

import os
import re
import subprocess
import sys
from collections import defaultdict

import m_simarm as A          # netlist parse: ports/inputs/outputs/gbnets/PINS

HERE = os.path.dirname(os.path.abspath(__file__))
BUILD = os.path.join(HERE, "m5", "simspi")
ARM_BUILD = os.path.join(HERE, "m5", "simarm")
NET = A.NET
IVERILOG, VVP = A.IVERILOG, A.VVP
PINS = A.PINS

# the five arm writes (Stlkv / June capture), address+value per frame
ARM_WRITES = "0108,0203,0600,0700,08ad"

# capture-enable flop Q nets (fpga-arm-register-netlist, 2026-08-12) — the
# armed state the SPI writes are supposed to reach
ARM_FLOP_QS = ["R13C8_Q4", "R14C8_Q2", "R15C9_Q0", "R15C9_Q2", "R14C9_Q3"]


def gb_groups():
    """Group the netlist's GB tap nets by spine index: {0..7: [net, ...]}."""
    g = defaultdict(list)
    for net in A.gbnets:
        m = re.search(r"_GB(\d)0$", net)
        if m:
            g[int(m.group(1))].append(net)
        else:                                  # non GBn0 family, always on clk
            g[-1].append(net)
    return g


def gen_tb(idx, path):
    """Testbench with GB index `idx` driven from the SCLK pad (idx<0 = baseline)."""
    groups = gb_groups()
    bs0 = A.cports[("BSRAM", "BSRAM_0")]
    with open(path, "w") as f:
        f.write("`timescale 1ns/1ps\nmodule tb;\n")
        f.write("  reg clk=0; always #5 clk=~clk;\n")
        for p in sorted(A.inputs):
            f.write(f"  reg {p} = 0;\n")
        for p in sorted(A.outputs):
            f.write(f"  wire {p};\n")
        for p in sorted(A.inouts):
            f.write(f"  wire {p};\n  pullup({p});\n")
        conn = ", ".join(f".{p}({p})" for p in A.ports)
        f.write(f"  top dut({conn});\n")
        f.write("  initial begin\n")
        n_sclk = 0
        for gi, nets in sorted(groups.items()):
            src = "clk"
            if gi == idx and gi >= 0:
                src = PINS["SCLK"]
                n_sclk = len(nets)
            for g in nets:
                f.write(f"    force dut.{g} = {src};\n")
        f.write("  end\n")
        f.write(f"  // candidate GB index {idx}: {n_sclk} taps driven from SCLK\n")

        f.write(f"""
  initial {PINS['SCLK']} = 1;
  initial {PINS['CSN']} = 1;
  task spi_byte(input [7:0] b); integer i; begin
    for (i=7;i>=0;i=i-1) begin
      {PINS['SCLK']} = 0; {PINS['SI']} = b[i]; #100;
      {PINS['SCLK']} = 1; #100;
    end
  end endtask
  task spi_frame(input [7:0] a, input [7:0] v); begin
    {PINS['CSN']} = 0; #200; spi_byte(a); spi_byte(v); #200; {PINS['CSN']} = 1; #400;
  end endtask

  integer cea_n=0, ada_n=0, drdy_n=0;
  always @(dut.{bs0['CEA']}) cea_n = cea_n+1;
  always @(dut.{bs0['ADA6']}) ada_n = ada_n+1;
  always @({PINS['DRDY']}) drdy_n = drdy_n+1;

  // SPI receiver detector (R16C9): LUT4_3.I0 is the SI pad and DFFE_0/1/2 form
  // a 3-bit bit-counter, all clocked from the same tile clock. If SCLK is on
  // this tile's spine the counter MUST advance 16 times per 2-byte frame; if it
  // is not, the counter is frozen. This is the sensitive test the arm flops
  // were not — those sit at reset values and never move without +force_arm.
  integer spi0_n=0, spi1_n=0, spi2_n=0, siq_n=0;
  always @(dut.R16C9_Q0) spi0_n = spi0_n+1;
  always @(dut.R16C9_Q1) spi1_n = spi1_n+1;
  always @(dut.R16C9_Q2) spi2_n = spi2_n+1;
  always @(dut.R16C9_Q3) siq_n = siq_n+1;

  task report(input [127:0] tag); begin
    $display("[%0s] spiCnt=%0d/%0d/%0d siQ=%0d cea=%0d ada=%0d drdy=%0d arm=%b%b%b%b%b",
      tag, spi0_n, spi1_n, spi2_n, siq_n, cea_n, ada_n, drdy_n,
      {', '.join('dut.' + q for q in ARM_FLOP_QS)});
    cea_n=0; ada_n=0; drdy_n=0; spi0_n=0; spi1_n=0; spi2_n=0; siq_n=0;
  end endtask

  integer k;
  reg [15:0] wlist [0:7];
  initial begin
    wlist[0]=16'h0108; wlist[1]=16'h0203; wlist[2]=16'h0600;
    wlist[3]=16'h0700; wlist[4]=16'h08ad;
    if ($test$plusargs("vcd")) begin $dumpfile("simspi.vcd"); $dumpvars(1, tb); end
    #2000;
    report("W0-idle");
    {PINS['IOR1B']} = 1; {PINS['IOB7B']} = 1;
    #30000;
    report("W1-pins");
    for (k=0;k<5;k=k+1) spi_frame(wlist[k][15:8], wlist[k][7:0]);
    #50000;
    report("W2-postspi");
    #50000;
    report("W3-late");
    $finish;
  end
endmodule
""")
    return n_sclk


def build():
    os.makedirs(BUILD, exist_ok=True)
    prims = os.path.join(ARM_BUILD, "prims_extra.v")
    cells = os.path.join(ARM_BUILD, "cells_sim_pruned.v")
    if not (os.path.exists(prims) and os.path.exists(cells)):
        print("primitives missing — run `python3 m_simarm.py build` first")
        return 1
    rc = 0
    for idx in [-1] + list(range(8)):
        tb = os.path.join(BUILD, f"tb_spi{idx}.v")
        n = gen_tb(idx, tb)
        out = os.path.join(BUILD, f"simspi{idx}.vvp")
        r = subprocess.run([IVERILOG, "-g2005", "-o", out, prims, cells, NET, tb],
                           capture_output=True, text=True)
        tag = "baseline (all taps on clk)" if idx < 0 else f"GB{idx}0 on SCLK ({n} taps)"
        print(f"  build idx={idx:2d}  {tag}  rc={r.returncode}")
        if r.returncode:
            print(r.stderr[-1500:])
            rc = r.returncode
    return rc


def run(idx, extra=""):
    out = os.path.join(BUILD, f"simspi{idx}.vvp")
    r = subprocess.run([VVP, out] + extra.split(), capture_output=True,
                       text=True, cwd=BUILD)
    lines = [l for l in r.stdout.splitlines() if l.startswith("[")]
    return lines


def sweep():
    groups = gb_groups()
    print("GB tap census (nets per spine index):")
    for gi in sorted(groups):
        label = "non-GBn0 family" if gi < 0 else f"GB{gi}0"
        print(f"  {label:16s} {len(groups[gi])} taps")
    print()
    print("Sweep: which GB index, when driven from the SCLK pad, lets the five")
    print("arm writes reach the arm flops? (arm=<R13C8_Q4 R14C8_Q2 R15C9_Q0 "
          "R15C9_Q2 R14C9_Q3>)")
    print()
    base = None
    for idx in [-1] + list(range(8)):
        lines = run(idx)
        tag = "baseline" if idx < 0 else f"GB{idx}0"
        post = next((l for l in lines if l.startswith("[W2-postspi]")), "(no output)")
        late = next((l for l in lines if l.startswith("[W3-late]")), "")
        if idx < 0:
            base = (post, late)
        flag = ""
        if base and idx >= 0 and (post, late) != base:
            flag = "   <== DIFFERS FROM BASELINE"
        print(f"--- {tag}{flag}")
        for l in lines:
            print("   ", l)


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else "build"
    if cmd == "build":
        sys.exit(build())
    elif cmd == "sweep":
        sweep()
    elif cmd == "run":
        for l in run(int(sys.argv[2]), sys.argv[3] if len(sys.argv) > 3 else ""):
            print(l)
    else:
        print(__doc__)
