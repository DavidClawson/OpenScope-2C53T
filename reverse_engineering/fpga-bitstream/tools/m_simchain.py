#!/usr/bin/env python3
"""m_simchain.py — chain-driven simulation (M23): NO GB-tap forcing.

Successor to m_simpolicy.py's sweep. The M10/M11 harness force-drove every
GB tap per experiment (that sweep *found* GB00=SCLK). Since M20-M22 the
clock topology is decoded inside the netlist itself:

    SCLK pad -> IBUF -> ... -> BLBDCLK3 -> SPINE16/24 -> GT00 taps
      -> GBO0 -> GB00 -> R16C9 SPI-receiver flops        (fuse+phase-rule)
    rPLL F4/F5/F6 -> TRPLL0CLK* -> SPINE18/21/26/29 -> ...-> GB20/GB50

so this harness forces NOTHING on the clock tree except the three rPLL
output pins (the sim model of rPLL is a parameter blackbox, and the PLL's
CLKIN attribution is still open per M20): they get the TB clock, which is
topologically equivalent to a perfectly-locked PLL and lets every downstream
domain ride its decoded chain.

Run on the FLATTENED netlist (tools/m_expand.py output) because the Python
cone/policy tooling cannot follow `define macros.

Usage:
  python3 m_simchain.py build     # write policy + compile vvp
  python3 m_simchain.py run       # simulate + verdict table
Acceptance: the R16C9 bit-counter (Q0/Q1/Q2) advances during the SPI-frame
window with the SCLK pad as its ONLY clock stimulus.
"""
import json
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import m_simpolicy as sp

WORK = sp.WORK
DEFAULT_NET = os.path.join(WORK, "scope_unpacked_m22_flat.v")
POLICY_PATH = os.path.join(WORK, "policy_spi_m22flat.json")

# rPLL output pins forced to the TB clock (blackbox-model substitute; see
# module docstring). These are ROOT wire names post-flatten.
PLL_PINS = ["R1C1_F4", "R1C1_F5", "R1C1_F6"]


def chain_probes(txt):
    """Pick simulation-level health probes along the decoded SCLK chain.

    The bit-counter itself stays frozen under the LB21 tie-0 compromise (its
    steering nets feed LSR lines -- documented since M15), so M23's acceptance
    is CHAIN INTEGRITY: count edges at the IBUF output, the BUFS-row spine,
    and the SPI-receiver flops' clock pins. All three must track the pad.
    """
    probes = {}
    m = re.search(r"IBUF R19C5_IBUF_A \(\s*\.O\((\w+)\)", txt)
    if m:
        probes["ibuf_out"] = m.group(1)
    # flop clock nets in the receiver tile
    for clknet in sorted(set(re.findall(r"\.CLK\((R16C9_CLK\d)\)", txt))):
        probes[clknet.lower()] = clknet
    # a spine wire carrying BLBDCLK3 (find its fuse-selected driver target)
    m = re.search(r"^assign (R\d+C\d+_SPINE1[67]) = (\S*BLBDCLK3\S*|\S+);", txt, re.M)
    if m:
        probes["spine16"] = m.group(1)
    # M25: oscillator-domain probes (TLBDCLK2 pad + a GB70 instance). The
    # TB toggles the R5C1_IA pad at 25 MHz (board_revisions.md: FPGA clock =
    # 25.000 MHz oscillator); these prove the dcs-fallback joins light the
    # previously-dark GB70 domain.
    m = re.search(r"IBUF R5C1_IBUF_A \(\s*\.O\((\w+)\)", txt)
    if m:
        probes["ibuf25"] = m.group(1)
    from collections import Counter
    gb70s = Counter(re.findall(r"\b(R\d+C\d+_GB70)\b", txt))
    if gb70s:
        probes["gb70"] = gb70s.most_common(1)[0][0]
    # M27: ALL receiver flops (R16C8/C9 Q0-Q5) as informational probes --
    # the D-cone is fully alive (leaf analysis: 15 flop + 29 LUT + 3 const),
    # so if NOTHING toggles under SPI frames the state machine is stuck in
    # its init state or the control path (CSN/SI routing) is incomplete.
    for t in ("R16C8", "R16C9"):
        for q in range(6):
            net = f"{t}_Q{q}"
            if re.search(rf"\b{net}\b", txt):
                probes[f"{t[1:6].lower()}_q{q}"] = net
    return probes


# probes that must agree for CHAIN INTEGRITY (SCLK path); the rest are
# informational (M25 oscillator domain)
INTEGRITY_PREFIXES = ("ibuf_out", "spine", "r16c9")


def gen_tb(policy, tb_path, probes):
    nl = sp.m_cone.Netlist(sp.NET)
    txt0 = open(sp.NET).read()
    inputs = set(re.findall(r"^input (\S+);", txt0, re.M))
    outputs = set(re.findall(r"^output (\S+);", txt0, re.M))
    inouts = set(re.findall(r"^inout (\S+);", txt0, re.M))
    writelist = "".join(
        f"    wlist_a[{i}]=8'h{a:02x}; wlist_v[{i}]=8'h{v:02x};\n"
        for i, (a, v) in enumerate(sp.ARM_WRITES))
    lines = []
    lines.append("`timescale 1ns/1ps\nmodule tb;")
    # M15-style quiet bring-up: clk stays 0 for the first 100ns while forces
    # land, THEN starts toggling (no x->1 posedge transients into the chain).
    lines.append("  reg clk=0;")
    lines.append("  initial begin #100; forever #5 clk = ~clk; end")
    # SPI pads idle-high AT DECLARATION (M15 race fix: no t=0 x->1 transient)
    for p in sorted(inputs):
        init = "1" if p in (sp.PINS["SCLK"], sp.PINS["CSN"]) else "0"
        lines.append(f"  reg {p} = {init};")
    # M25: 25 MHz oscillator on the TLBDCLK2 pad (board fact), free-running
    # from t=0 -- feeds the dcs-fallback join domain (GB70/GB60 chains).
    if "R5C1_IA" in inputs:
        lines.append("  initial forever #20 R5C1_IA = ~R5C1_IA;")
    for p in sorted(outputs):
        lines.append(f"  wire {p};")
    for p in sorted(inouts):
        lines.append(f"  wire {p};\n  pullup({p});")
    conn = ", ".join(f".{p}({p})" for p in sorted(nl.module_ports))
    lines.append(f"  top dut({conn});")
    lines.append("  initial begin")
    for net in policy["tie0"]:
        lines.append(f"    force dut.{net} = 1'b0;")
    for net in policy["tiex"]:
        lines.append(f"    force dut.{net} = 1'bx;")
    for pin in PLL_PINS:
        lines.append(f"    force dut.{pin} = clk;")
    lines.append("  end")
    # probe monitors: named edge counters along the decoded chain
    probe_names = list(probes)
    probe_decls = "".join(f"  integer pr{i}_n=0;\n" for i in range(len(probe_names)))
    probe_mons = "".join(
        f"  always @(dut.{probes[name]}) pr{i}_n = pr{i}_n + 1;\n"
        for i, name in enumerate(probe_names))
    probe_fmt = "".join(f" {name}=%0d" for name in probe_names)
    probe_args = "".join(f", pr{i}_n" for i in range(len(probe_names)))
    probe_reset = "".join(f" pr{i}_n=0;" for i in range(len(probe_names)))
    lines.append(f"""
  integer k;
  integer spi0_n=0, spi1_n=0, spi2_n=0;
{probe_decls}
  reg [7:0] wlist_a [0:4];
  reg [7:0] wlist_v [0:4];
  initial begin
{writelist}  end
  task spi_byte(input [7:0] b); integer i; begin
    for (i=7;i>=0;i=i-1) begin
      {sp.PINS['SCLK']} = 0; {sp.PINS['SI']} = b[i]; #100;
      {sp.PINS['SCLK']} = 1; #100;
    end
  end endtask
  task spi_frame(input [7:0] a, input [7:0] v); begin
    {sp.PINS['CSN']} = 0; #200; spi_byte(a); spi_byte(v); #200; {sp.PINS['CSN']} = 1; #400;
  end endtask

{probe_mons}
  always @(dut.R16C9_Q0) spi0_n = spi0_n+1;
  always @(dut.R16C9_Q1) spi1_n = spi1_n+1;
  always @(dut.R16C9_Q2) spi2_n = spi2_n+1;
  task report(input [127:0] tag); begin
    $display("[%0s] spiCnt=%0d/%0d/%0d{probe_fmt}", tag, spi0_n, spi1_n, spi2_n{probe_args});
    spi0_n=0; spi1_n=0; spi2_n=0;{probe_reset}
  end endtask

  initial begin
    #2000;
    report("W0-idle");
    {sp.PINS['IOR1B']} = 1; {sp.PINS['IOB7B']} = 1;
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


def build():
    sp.set_net(DEFAULT_NET)
    policy, cells, dead = sp.make_policy("spi")
    with open(POLICY_PATH, "w") as f:
        json.dump(policy, f, indent=1)
    print(f"chain-mode policy: {len(cells)} cells, {len(dead)} dead "
          f"(tie0={len(policy['tie0'])}, tiex={len(policy['tiex'])}, "
          f"clock_infra left to the chains={len(policy['clock_infra'])})")
    if policy["unclassified"]:
        print("  WARNING unclassified tie0:", policy["unclassified"][:3])
    prims = os.path.join(sp.WORK, "simarm", "prims_extra.v")
    cells_f = os.path.join(sp.WORK, "simarm", "cells_sim_pruned.v")
    if not (os.path.exists(prims) and os.path.exists(cells_f)):
        print("primitives missing — run m_simarm.py build first")
        return 1
    os.makedirs(sp.BUILD, exist_ok=True)
    txt = open(sp.NET).read()
    probes = chain_probes(txt)
    print(f"  chain probes: {probes}")
    tb = os.path.join(sp.BUILD, "tb_chain.v")
    gen_tb(policy, tb, probes)
    out = os.path.join(sp.BUILD, "simchain.vvp")
    r = subprocess.run([sp.IVERILOG, "-g2005", "-o", out,
                        cells_f, prims, sp.NET, tb],
                       capture_output=True, text=True)
    print(f"  build rc={r.returncode}")
    if r.returncode:
        print(r.stderr[-2000:])
    return r.returncode


def run():
    sp.set_net(DEFAULT_NET)
    out = os.path.join(sp.BUILD, "simchain.vvp")
    if not os.path.exists(out):
        print("no vvp — run build first")
        return 1
    r = subprocess.run([sp.VVP, out], capture_output=True, text=True, cwd=sp.BUILD)
    rows = [l for l in r.stdout.splitlines() if l.startswith("[")]
    for l in rows:
        print("  ", l)
    if r.stderr.strip():
        print("  stderr:", r.stderr.strip()[:400])

    def rowvals(window):
        for l in rows:
            if f"[{window}" in l:
                d = {"spi": tuple(int(x) for x in
                                  re.search(r"spiCnt=(\d+)/(\d+)/(\d+)", l).groups())}
                for k, v in re.findall(r"\b(\w+)=(\d+)", l):
                    if k != "spiCnt":
                        d[k] = int(v)
                return d
        return {}

    idle = [rowvals(w) for w in ("W0-idle", "W1-pins")]
    active = [rowvals(w) for w in ("W2-postspi", "W3-late")]
    probe_keys = [k for k in (active[0] or {}) if k != "spi"]
    integ = [k for k in probe_keys if k.startswith(INTEGRITY_PREFIXES)]
    info = [k for k in probe_keys if k not in integ]
    mx = {k: max([r.get(k, 0) for r in active], default=0) for k in probe_keys}
    mi = {k: max([r.get(k, 0) for r in idle], default=0) for k in probe_keys}
    print(f"\nSCLK-integrity probes  idle-max={ {k: mi[k] for k in integ} }"
          f"  frame-max={ {k: mx[k] for k in integ} }")
    ok = all(mx.get(k, 0) > mi.get(k, 0) and mx.get(k, 0) > 0 for k in integ) \
        if integ else False
    # chain integrity: every integrity probe should see the SAME edge count
    # once past the IBUF (pure wire chain, no combinational duplication)
    vals = [mx.get(k, 0) for k in integ]
    consistent = len(set(vals)) <= 1 if vals else False
    if info:
        print(f"oscillator-domain probes (M25, informational): "
              + ", ".join(f"{k}: idle={mi.get(k, 0)} frame={mx.get(k, 0)}"
                          for k in info))
    print("VERDICT: " + ("CHAIN INTEGRITY OK — SCLK propagates pad->flop CLK "
                          "with zero GB forcing" if ok and consistent else
                          "chain partially/wholly silent or inconsistent "
                          "(inspect probe counts above)"))
    # M27 correction: the "bit-counter frozen under tie-0" narrative is
    # FALSIFIED. DFFCE CLEAR is active-HIGH (tie-0 = clear never asserted =
    # benign), the receiver D-cone is fully alive (leaf analysis: 15 flop +
    # 29 LUT leaves, 3 const, 0 floating), and the sim shows the receiver
    # FSM cycling under SPI frames (R16C8_Q0-Q5 and R16C9_Q3/Q4 toggle).
    # R16C9_Q0/Q1/Q2 (M11's "bit counter" guess) stay quiet -- they are not
    # the counter; receiver-FSM characterization is the follow-up.
    spi_active = max((r.get("spi", (0, 0, 0)) for r in active), default=(0, 0, 0))
    if spi_active == (0, 0, 0):
        print("note: R16C9_Q0/Q1/Q2 silent under frames (M11's 'bit-counter' "
              "guess was wrong -- see M27: receiver FSM cycles on other Qs; "
              "tie-0 LB21 is benign, DFFCE CLEAR is active-high).")
    return 0


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else "build"
    sys.exit({"build": build, "run": run}.get(cmd, lambda: print(__doc__))())