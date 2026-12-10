#!/usr/bin/env python3
"""m_gate40.py — watch the GB40/GB10 gate LUT outputs + their counter flops in
the M7 capture sim, to measure the BSRAM_1/2 write-clock division pattern.

The forced-clock harness overrides the GB *taps*, but the gate LUTs
(R4C13_LUT4_7 -> GB40, R4C13_LUT4_1 -> GB10) and their upstream counters are
ordinary fabric logic clocked from the forced GBs — they tick, so their
outputs show the true division ratio and its arm/run dependence.

Usage: python3 m_gate40.py [extra +plusargs]   (default +force_arm +force_run)
"""
import os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import m_capture as C

WATCH = ["R4C13_F7", "R4C13_F1",
         "R7C12_Q4", "R7C12_Q5", "R13C8_Q1", "R13C8_Q2", "R13C8_Q3",
         "R5C12_Q1", "R12C12_Q1"]

TB = os.path.join(C.BUILD, "tb_cap.v")

def build_patched():
    rc = C.gen()
    if rc:
        sys.exit(rc)
    txt = open(TB).read()
    sigs = ", ".join(f"dut.{w}" for w in WATCH)
    block = f"""
  // --- m_gate40 watch block ---
  integer wg_n;
  initial wg_n = 0;
  always @(posedge clk) if ($test$plusargs("watchgates")) begin
    $display("[g] %0t {'%b ' * len(WATCH)}", $time, {sigs});
    wg_n = wg_n + 1;
  end
"""
    txt = txt.replace("endmodule", block + "\nendmodule")
    open(TB, "w").write(txt)
    r = subprocess.run([C.IVERILOG, "-g2005", "-o",
                        os.path.join(C.BUILD, "simcap.vvp"),
                        os.path.join(C.BUILD, "prims_cap.v"),
                        os.path.join(C.BUILD, "cells_sim_capture.v"), C.NET, TB],
                       capture_output=True, text=True)
    if r.returncode:
        print(r.stderr[-2000:])
        sys.exit(1)

def run_and_analyze(extra):
    r = subprocess.run([C.VVP, os.path.join(C.BUILD, "simcap.vvp"),
                        "+watchgates"] + extra,
                       capture_output=True, text=True, cwd=C.BUILD)
    rows = []
    for line in r.stdout.splitlines():
        if line.startswith("[g]"):
            parts = line.split()
            rows.append((int(parts[1]), [p for p in parts[2:]]))
        elif line.startswith("["):
            print(line)
    print(f"\n{len(rows)} samples")
    if not rows:
        print(r.stdout[-1500:]); return
    # per-signal analysis over thirds of the run
    n = len(rows)
    for i, name in enumerate(WATCH):
        segs = []
        for a, b, tag in ((0, n//3, "pre"), (n//3, 2*n//3, "mid"), (2*n//3, n, "post")):
            h = [1 if rows[j][1][i] == "1" else 0 for j in range(a, b)]
            edges = [j for j in range(len(h)-1) if h[j] == 0 and h[j+1] == 1]
            if len(edges) >= 2:
                iv = sorted({edges[k+1]-edges[k] for k in range(len(edges)-1)})
                segs.append(f"{tag}: period{iv} n={len(edges)}")
            else:
                segs.append(f"{tag}: flat({sum(h)}/{len(h)})")
        print(f"{name:12s} {'; '.join(segs)}")

if __name__ == "__main__":
    extra = sys.argv[1:] or ["+force_arm", "+force_run"]
    build_patched()
    run_and_analyze(extra)
