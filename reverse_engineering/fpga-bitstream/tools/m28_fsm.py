#!/usr/bin/env python3
"""m28_fsm.py — receiver FSM extraction (M28).

The M27 sim proved the SPI-receiver flops CYCLE under frames (the M15
"frozen bit-counter" narrative was falsified: DFFCE CLEAR is active-high, so
the LB21 tie-0 is benign). This tool extracts the ACTUAL synchronous FSM:

    state bits : 14 flops -- R16C8_Q0..Q5, R16C9_Q0..Q5, R17C14_Q0..Q1
                 (all SCLK/GB00-clocked, CE=VCC, CLEAR=LSR=LB21 tie-0)
    next-state : 15 LUT4s (6 @ R16C8, 6 @ R16C9 [idx 0-4,6], 3 @ R17C14)
    inputs     : SI pad (R19C18_IB) + constants; CSN does NOT reach the cone
    outputs    : downstream flops (e.g. R14C9_*, R17C14_DFFE_2)

Modes:
  extract  -- cone graph + LUT truth-table decode + per-flop D equations
  trace    -- build+run a trace sim dumping (time, SI, CSN, state) per edge
  verify   -- replay the extracted equations on the trace, compare

Usage:
  python3 m28_fsm.py extract
  python3 m28_fsm.py trace
  python3 m28_fsm.py verify
"""
import os
import re
import sys
from collections import Counter, defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import m_simpolicy as sp

NET = os.path.join(sp.WORK, "scope_unpacked_m22_flat.v")  # flattened m22
TRACE = os.path.join(sp.WORK, os.environ.get("M28_TRACE", "m28_trace.log"))

# --------------------------------------------------------------------------
# netlist parsing (alias-resolved)
# --------------------------------------------------------------------------


def load(path=NET):
    txt = open(path).read()
    alias = {}
    for m in re.finditer(r"^`define (\S+) (\S+)$", txt, re.M):
        alias[m.group(1)] = m.group(2)

    def resolve(w, seen=0):
        while w in alias and seen < 64:
            w = alias[w]
            seen += 1
        return w.lstrip("`")

    cells = {}
    for m in re.finditer(r"^(\w+) (\S+) \(\n(.*?)\n\);", txt, re.M | re.S):
        typ, name, body = m.groups()
        pp = dict(re.findall(r"\.(\w+)\((\w+)\)", body))
        cells[name] = (typ, pp)
    init = {}
    for m in re.finditer(r"defparam (\S+)\.INIT = 16'h([0-9a-f]+)", txt):
        init[m.group(1)] = int(m.group(2), 16)

    drvout = defaultdict(list)   # net -> [(cell, typ, outpin)]
    for name, (typ, pp) in cells.items():
        for p, net in pp.items():
            if p in ("Q", "F", "O"):
                drvout[resolve(net)].append((name, typ, p))
    assign_src = defaultdict(list)  # dest net -> source nets
    assign_dst = defaultdict(list)
    for m in re.finditer(r"^assign `?(\S+?)`? = `?(\S+?)`?;", txt, re.M):
        d, s = resolve(m.group(1)), resolve(m.group(2))
        assign_src[d].append(s)
        assign_dst[s].append(d)
    return txt, resolve, cells, init, drvout, assign_src, assign_dst


# --------------------------------------------------------------------------
# LUT decode
# --------------------------------------------------------------------------

# Simple-function library: name -> predicate over (i0,i1,i2,i3) -> out bit
def _mk(name, fn):
    return name, fn


LIB = [
    _mk("C0", lambda a, b, c, d: 0),
    _mk("C1", lambda a, b, c, d: 1),
    _mk("A", lambda a, b, c, d: a),
    _mk("!A", lambda a, b, c, d: not a),
    _mk("B", lambda a, b, c, d: b),
    _mk("!B", lambda a, b, c, d: not b),
    _mk("C", lambda a, b, c, d: c),
    _mk("!C", lambda a, b, c, d: not c),
    _mk("D", lambda a, b, c, d: d),
    _mk("!D", lambda a, b, c, d: not d),
    _mk("A&B", lambda a, b, c, d: a and b),
    _mk("A|B", lambda a, b, c, d: a or b),
    _mk("!(A&B)", lambda a, b, c, d: not (a and b)),
    _mk("!(A|B)", lambda a, b, c, d: not (a or b)),
    _mk("A^B", lambda a, b, c, d: a != b),
    _mk("!(A^B)", lambda a, b, c, d: a == b),
    _mk("A&B&C", lambda a, b, c, d: a and b and c),
    _mk("A|B|C", lambda a, b, c, d: a or b or c),
    _mk("A&B&C&D", lambda a, b, c, d: a and b and c and d),
    _mk("A|B|C|D", lambda a, b, c, d: a or b or c or d),
    _mk("!(A&B&C)", lambda a, b, c, d: not (a and b and c)),
    _mk("!(A|B|C)", lambda a, b, c, d: not (a or b or c)),
    _mk("!(A&B&C&D)", lambda a, b, c, d: not (a and b and c and d)),
    _mk("!(A|B|C|D)", lambda a, b, c, d: not (a or b or c or d)),
    _mk("A^B^C", lambda a, b, c, d: a != b != c),
    _mk("A^B^C^D", lambda a, b, c, d: a != b != c != d),
    _mk("MUX(B,A,C)", lambda a, b, c, d: c if b else a),   # B selects
    _mk("MUX(D,A,B)", lambda a, b, c, d: b if d else a),
    _mk("MUX(D,B,C)", lambda a, b, c, d: c if d else b),
    _mk("MUX(A,C,D)", lambda a, b, c, d: d if a else c),
    _mk("MAJ(A,B,C)", lambda a, b, c, d: (a and b) or (a and c) or (b and c)),
    _mk("XOR3(A,B,C)", lambda a, b, c, d: a != b != c),
]
# extend library with 2-input AND/OR over any pair, and common 3/4-input forms
for i, n1 in enumerate("ABCD"):
    for j, n2 in enumerate("ABCD"):
        if i < j:
            LIB.append(_mk(f"{n1}&{n2}", lambda a, b, c, d, i=i, j=j:
                           [a, b, c, d][i] and [a, b, c, d][j]))
            LIB.append(_mk(f"{n1}|{n2}", lambda a, b, c, d, i=i, j=j:
                           [a, b, c, d][i] or [a, b, c, d][j]))


def decode_lut(init):
    """Return (name, fn) for a LUT4 INIT, or None if not a simple function."""
    bits = [(init >> (i3 * 8 + i2 * 4 + i1 * 2 + i0)) & 1
            for i3 in range(2) for i2 in range(2) for i1 in range(2)
            for i0 in range(2)]
    # bits[k] where k = i3*8+i2*4+i1*2+i0
    for name, fn in LIB:
        ok = True
        for i3 in range(2):
            for i2 in range(2):
                for i1 in range(2):
                    for i0 in range(2):
                        k = i3 * 8 + i2 * 4 + i1 * 2 + i0
                        if fn(i0, i1, i2, i3) != bool(bits[k]):
                            ok = False
                            break
                    if not ok:
                        break
                if not ok:
                    break
            if not ok:
                break
        if ok:
            return name, fn
    return None, None


def minterms(init):
    return [i for i in range(16) if (init >> i) & 1]


# --------------------------------------------------------------------------
# cone extraction
# --------------------------------------------------------------------------

STATE_SEEDS = ([f"R16C8_Q{j}" for j in range(6)] +
               [f"R16C9_Q{j}" for j in range(6)] +
               ["R17C14_Q0", "R17C14_Q1"])


def cone_full(seeds, resolve, cells, drvout, assign_src):
    """Backward cone; returns (cells, nets). Expands each cell's other pins."""
    cells_hit = set()
    nets_hit = set()
    stack = [resolve(s) for s in seeds]
    while stack:
        w = stack.pop()
        if w in nets_hit:
            continue
        nets_hit.add(w)
        for (name, typ, p) in drvout.get(w, ()):
            if name not in cells_hit:
                cells_hit.add(name)
                for q, net in cells[name][1].items():
                    if q != p:
                        stack.append(resolve(net))
        for s in assign_src.get(w, ()):
            stack.append(s)
    return cells_hit, nets_hit


def source_of(net, resolve, cells, drvout, assign_src, depth=0, _seen=None):
    """Resolve a net to its semantic source: ('FLOP',cell) ('INPUT',pad)
    ('CONST',v) ('LUT',cell) ('AMB',net) or ('UNK',net)."""
    if net in ("VCC", "VSS", "1'b1", "1'b0"):
        return ("CONST", net)
    if depth > 60:
        return ("DEPTH", resolve(net))
    w = resolve(net)
    for (name, typ, p) in drvout.get(w, ()):
        if typ == "IBUF":
            return ("INPUT", cells[name][1].get("I", w))
        if typ.startswith("DFF"):
            return ("FLOP", name)
        if typ.startswith("LUT"):
            return ("LUT", name)
        return (typ, name)
    srcs = assign_src.get(w, [])
    if len(srcs) == 1:
        return source_of(srcs[0], resolve, cells, drvout, assign_src,
                         depth + 1, _seen)
    if not srcs:
        return ("UNK", w)
    return ("AMB", w)


def extract():
    txt, resolve, cells, init, drvout, assign_src, assign_dst = load()
    flops, nets = cone_full(STATE_SEEDS, resolve, cells, drvout, assign_src)
    print(f"cone: {len(flops)} cells, {len(nets)} nets")
    kinds = Counter()
    for n in flops:
        kinds[cells[n][0]] += 1
    print("kinds:", dict(kinds))

    # ---- clock-net check: are all FSM flop CLK nets the same resolved net?
    clks = set()
    for n in flops:
        typ, pp = cells[n]
        if typ.startswith("DFF"):
            clks.add(resolve(pp.get("CLK", "")))
    print(f"FSM clock nets (resolved): {sorted(clks)}")
    ces = set()
    for n in flops:
        typ, pp = cells[n]
        if typ.startswith("DFF"):
            ces.add(resolve(pp.get("CE", "")))
    print(f"FSM CE nets: {sorted(ces)}")
    clr = set()
    for n in flops:
        typ, pp = cells[n]
        if typ.startswith("DFF"):
            clr.add(resolve(pp.get("CLEAR", "")))
    print(f"FSM CLEAR nets: {sorted(clr)}")

    # ---- LUT decode + equations
    luts = sorted(n for n in flops if cells[n][0].startswith("LUT"))
    flopq = {n: resolve(cells[n][1]["Q"]) for n in flops
             if cells[n][0].startswith("DFF")}
    print("\n== LUTs ==")
    lut_fn = {}
    for n in luts:
        typ, pp = cells[n]
        iv = init.get(n)
        name, fn = decode_lut(iv) if iv is not None else (None, None)
        lut_fn[n] = (iv, name, fn)
        srcs = {p: source_of(pp[p], resolve, cells, drvout, assign_src)
                for p in ("I0", "I1", "I2", "I3") if p in pp}
        s = " ".join(f"{p}={v[0]}:{v[1]}" for p, v in sorted(srcs.items()))
        print(f"  {n}: INIT={iv:04x} minterms={minterms(iv)} -> {name or 'COMPLEX'}")
        print(f"      inputs: {s}")

    # ---- flop equations
    print("\n== flops (state bits) ==")
    for n in sorted(flops):
        typ, pp = cells[n]
        if not typ.startswith("DFF"):
            continue
        dnet = resolve(pp["D"])
        dsrc = drvout.get(dnet, [])
        eq = "?"
        if dsrc:
            dn, dt, dp = dsrc[0]
            if dt.startswith("LUT"):
                iv, name, fn = lut_fn.get(dn, (None, None, None))
                eq = (f"{name or 'COMPLEX'}({iv:04x})" if iv is not None
                      else (name or "COMPLEX"))
            else:
                eq = f"{dt}:{dn}"
        else:
            eq = f"CONST->{dnet}"
        print(f"  {flopq[n]} <- {eq}   [D={dnet}]")

    # ---- inputs and outputs
    print("\n== external inputs feeding LUTs ==")
    inputs = set()
    for n in luts:
        typ, pp = cells[n]
        for p in ("I0", "I1", "I2", "I3"):
            if p in pp:
                src = source_of(pp[p], resolve, cells, drvout, assign_src)
                if src[0] == "INPUT":
                    inputs.add(src[1])
    print(" ", sorted(inputs))

    print("\n== state-bit forward consumers (outputs) ==")
    for q in sorted(flopq):
        cons = []
        for n2 in flops:
            typ2, pp2 = cells[n2]
            for p, net in pp2.items():
                if resolve(net) == flopq[q] and n2 != q:
                    cons.append(f"{n2}.{p}")
        # also assigns out of the tile
        out = assign_dst.get(flopq[q], [])
        print(f"  {q}: internal={cons} assign-out={out[:4]}")


# --------------------------------------------------------------------------
# trace: capture the FSM state trajectory under the m_simchain SPI stimulus
# --------------------------------------------------------------------------

PLL_PINS = ["R1C1_F4", "R1C1_F5", "R1C1_F6"]
# state-bit order (MSB..LSB) for the trace bus
STATE_BITS = ([f"R16C8_Q{j}" for j in range(5, -1, -1)] +
              [f"R16C9_Q{j}" for j in range(5, -1, -1)] +
              ["R17C14_Q1", "R17C14_Q0"])
# flop D nets (LUT outputs) forced to 0 through the clock-tree startup
# transient so the regs capture a valid 0 instead of X. R16C9_F5 skipped
# (it is VCC-driven -> Q5 powers up 1 by design).
DNETS = ([f"R16C8_F{j}" for j in range(6)] +
         [f"R16C9_F{j}" for j in range(5)] +
         ["R17C14_F0", "R17C14_F1"])


def gen_trace_tb(tb_path):
    sp.set_net(NET)
    policy, cells, dead = sp.make_policy("spi")
    txt0 = open(NET).read()
    inputs = set(re.findall(r"^input (\S+);", txt0, re.M))
    outputs = set(re.findall(r"^output (\S+);", txt0, re.M))
    inouts = set(re.findall(r"^inout (\S+);", txt0, re.M))
    writelist = "".join(
        f"    wlist_a[{i}]=8'h{a:02x}; wlist_v[{i}]=8'h{v:02x};\n"
        for i, (a, v) in enumerate(sp.ARM_WRITES))
    lines = []
    lines.append("`timescale 1ns/1ps\nmodule tb;")
    lines.append("  reg clk=0;")
    lines.append("  initial begin #100; forever #5 clk = ~clk; end")
    for p in sorted(inputs):
        init = "1" if p in (sp.PINS["SCLK"], sp.PINS["CSN"]) else "0"
        lines.append(f"  reg {p} = {init};")
    if "R5C1_IA" in inputs:
        lines.append("  initial forever #20 R5C1_IA = ~R5C1_IA;")
    for p in sorted(outputs):
        lines.append(f"  wire {p};")
    for p in sorted(inouts):
        lines.append(f"  wire {p};\n  pullup({p});")
    conn = ", ".join(f".{p}({p})" for p in
                     sorted(sp.m_cone.Netlist(NET).module_ports))
    lines.append(f"  top dut({conn});")
    # state bus (hierarchical refs into dut)
    bus = ", ".join(f"dut.{b}" for b in STATE_BITS)
    lines.append(f"  wire [13:0] st = {{{bus}}};")
    lines.append("  initial begin")
    for net in policy["tie0"]:
        # M31: opt-in CSN-gate. tie0 == the 3 LB21 branches; drive them to CSN
        # (pad R19C18_IA) instead of 0 to retire tie-0. Behavior-identical
        # during frames for CSN-gated SCLK (M29); differs only mid-frame abort.
        if os.environ.get("M28_CSN_GATE") and net.endswith("_LB21"):
            lines.append(f"    force dut.{net} = {sp.PINS['CSN']};")
        else:
            lines.append(f"    force dut.{net} = 1'b0;")
    for net in policy["tiex"]:
        lines.append(f"    force dut.{net} = 1'bx;")
    for pin in PLL_PINS:
        lines.append(f"    force dut.{pin} = clk;")
    lines.append("  end")
    # force state Q nets AND their D nets to 0; holding through the whole
    # pre-frame window guarantees the clock-tree startup transient (whenever
    # it lands) captures a valid 0 into the regs, breaking the closed X-loop.
    reset_nets = STATE_BITS + DNETS
    reset_stmts = "\n".join(f"    force dut.{b} = 1'b0;" for b in reset_nets)
    release_stmts = "\n".join(f"    release dut.{b};" for b in reset_nets)
    lines.append(f"""
  integer fd;
  integer wlist_a [0:4]; integer wlist_v [0:4];
  initial begin {writelist} end
  task spi_byte(input [7:0] b); integer i; begin
    for (i=7;i>=0;i=i-1) begin
      {sp.PINS['SCLK']} = 0; {sp.PINS['SI']} = b[i]; #100;
      {sp.PINS['SCLK']} = 1; #100;
    end
  end endtask
  task spi_frame(input [7:0] a, input [7:0] v); begin
    {sp.PINS['CSN']} = 0; #200; spi_byte(a); spi_byte(v); #200;
    {sp.PINS['CSN']} = 1; #400;
  end endtask
  integer k;
  // power-on reset workaround: the clock tree has a startup transient that
  // captures X into the 5 core flops (R16C9_Q0/1/2, R17C14_Q0/1) before the
  // DFFCE INIT=0 settles -> closed X-loop. Hold all state at 0 for 500ns so
  // the regs capture valid D, then release (intended INIT=0 state).
  initial begin
{reset_stmts}
    #31000;
{release_stmts}
  end
  // mid-frame probe: are only the state-Qs X, or does a non-state input float?
  initial begin
    #40000;
    $display("MID state r16c8=%b r16c9=%b r17=%b",
             {{dut.R16C8_Q5, dut.R16C8_Q4, dut.R16C8_Q3,
               dut.R16C8_Q2, dut.R16C8_Q1, dut.R16C8_Q0}},
             {{dut.R16C9_Q5, dut.R16C9_Q4, dut.R16C9_Q3,
               dut.R16C9_Q2, dut.R16C9_Q1, dut.R16C9_Q0}},
             {{dut.R17C14_Q1, dut.R17C14_Q0}});
    $display("MID R16C9_LUT4_0 A0=%b B0=%b C0=%b D0=%b F=%b",
             dut.R16C9_A0, dut.R16C9_B0, dut.R16C9_C0, dut.R16C9_D0,
             dut.R16C9_F0);
    $display("MID R16C9_LUT4_6 A6=%b B6=%b C6=%b D6=%b F=%b",
             dut.R16C9_A6, dut.R16C9_B6, dut.R16C9_C6, dut.R16C9_D6,
             dut.R16C9_F6);
    $display("MID R17C14_LUT4_0 A0=%b B0=%b C0=%b D0=%b F=%b",
             dut.R17C14_A0, dut.R17C14_B0, dut.R17C14_C0, dut.R17C14_D0,
             dut.R17C14_F0);
    $display("MID R17C14_LUT4_1 A1=%b B1=%b C1=%b D1=%b F=%b",
             dut.R17C14_A1, dut.R17C14_B1, dut.R17C14_C1, dut.R17C14_D1,
             dut.R17C14_F1);
  end
  // debug: state right after init, before any SPI activity
  initial begin
    #1;
    $display("DBG t=1  r17 q=%b clk=%b ce=%b clr=%b f0=%b f1=%b",
             {{dut.R17C14_Q1, dut.R17C14_Q0}}, dut.R17C14_CLK0,
             dut.R17C14_CE0, dut.R17C14_LSR0, dut.R17C14_F0, dut.R17C14_F1);
    $display("DBG t=1  r16c9 q=%b clk=%b ce=%b clr=%b",
             {{dut.R16C9_Q5, dut.R16C9_Q4, dut.R16C9_Q3,
               dut.R16C9_Q2, dut.R16C9_Q1, dut.R16C9_Q0}},
             dut.R16C9_CLK0, dut.R16C9_CE0, dut.R16C9_LSR0);
    $display("DBG t=1  r16c8 q=%b clk=%b ce=%b clr=%b",
             {{dut.R16C8_Q5, dut.R16C8_Q4, dut.R16C8_Q3,
               dut.R16C8_Q2, dut.R16C8_Q1, dut.R16C8_Q0}},
             dut.R16C8_CLK0, dut.R16C8_CE0, dut.R16C8_LSR0);
    $display("DBG t=1  lb21: r16c8=%b r16c9=%b r17c14=%b",
             dut.R16C8_LB21, dut.R16C9_LB21, dut.R17C14_LB21);
    $display("DBG t=1  R17C14_LUT4_0 pins A0=%b B0=%b C0=%b D0=%b F=%b",
             dut.R17C14_A0, dut.R17C14_B0, dut.R17C14_C0, dut.R17C14_D0,
             dut.R17C14_F0);
    $display("DBG t=1  R16C9_LUT4_0 pins A0=%b B0=%b C0=%b D0=%b F=%b",
             dut.R16C9_A0, dut.R16C9_B0, dut.R16C9_C0, dut.R16C9_D0,
             dut.R16C9_F0);
    $display("DBG t=1  R16C9_LUT4_6 pins A0=%b B0=%b C0=%b D0=%b F=%b",
             dut.R16C9_A6, dut.R16C9_B6, dut.R16C9_C6, dut.R16C9_D6,
             dut.R16C9_F6);
  end
  initial begin
    fd = $fopen("{TRACE}", "w");
    // header
    $fwrite(fd, "t si csn clk9 clk17 st\\n");
    #2000;
    // m_simchain-identical control pins + settling before the frames
    {sp.PINS['IOR1B']} = 1; {sp.PINS['IOB7B']} = 1;
    #30000;
    for (k=0;k<5;k=k+1) spi_frame(wlist_a[k], wlist_v[k]);
    #50000;
    // one-time control-net snapshot (debug the x's) -> stdout
    $display("SNAP r17clk=%b r17ce=%b r17clr=%b r17q=%b",
            dut.R17C14_CLK0, dut.R17C14_CE0, dut.R17C14_LSR0,
            {{dut.R17C14_Q1, dut.R17C14_Q0}});
    $display("SNAP r16c9clk=%b ce=%b clr=%b q=%b",
            dut.R16C9_CLK0, dut.R16C9_CE0, dut.R16C9_LSR0,
            {{dut.R16C9_Q5, dut.R16C9_Q4, dut.R16C9_Q3,
              dut.R16C9_Q2, dut.R16C9_Q1, dut.R16C9_Q0}});
    $fclose(fd);
    $finish;
  end
  // trace at every SCLK rising edge (FSM clock = R16C9_CLK0 = GB00)
  always @(posedge dut.R16C9_CLK0)
    $fwrite(fd, "%0t %b %b %b %b %b\\n",
            $time, dut.{sp.PINS['SI']}, dut.{sp.PINS['CSN']},
            dut.R16C9_CLK0, dut.R17C14_CLK0, st);
endmodule
""")
    with open(tb_path, "w") as f:
        f.write("\n".join(lines))


def trace():
    import subprocess
    sp.set_net(NET)
    os.makedirs(sp.BUILD, exist_ok=True)
    tb = os.path.join(sp.BUILD, "tb_m28trace.v")
    gen_trace_tb(tb)
    out = os.path.join(sp.BUILD, "m28trace.vvp")
    prims = os.path.join(sp.WORK, "simarm", "prims_extra.v")
    cells_f = os.path.join(sp.WORK, "simarm", "cells_sim_pruned.v")
    r = subprocess.run([sp.IVERILOG, "-g2005", "-o", out,
                        cells_f, prims, NET, tb],
                       capture_output=True, text=True)
    print(f"build rc={r.returncode}")
    if r.returncode:
        print(r.stderr[-2500:])
        return 1
    r = subprocess.run([sp.VVP, out], capture_output=True, text=True,
                       cwd=sp.BUILD)
    if r.stderr.strip():
        print("stderr:", r.stderr.strip()[:400])
    for l in r.stdout.splitlines():
        if l.startswith(("SNAP", "DBG", "MID")):
            print(" ", l)
    # parse + report
    rows = []
    with open(TRACE) as f:
        next(f)  # header
        for line in f:
            parts = line.split()
            if len(parts) < 6 or not parts[0][:1].isdigit():
                continue
            t, si, csn, c9, c17, st = parts[0], parts[1], parts[2], \
                parts[3], parts[4], parts[5]
            rows.append((int(t), si, csn, c9, c17, st))
    print(f"trace: {len(rows)} SCLK rising edges captured -> {TRACE}")
    # clock coherence check
    bad = [r0 for r0 in rows if r0[3] != "1" or r0[4] != "1"]
    print(f"clock coherence: {len(rows)-len(bad)}/{len(rows)} edges have "
          f"R16C9_CLK0=1 and R17C14_CLK0=1 at sample time")
    print("\n  t(ns)   si csn | R16C8_Q5..Q0 R16C9_Q5..Q0 R17C14_Q1Q0")
    for (t, si, csn, c9, c17, st) in rows:
        c8, c9q, c17 = st[0:6], st[6:12], st[12:14]
        print(f" {t//1000:>7}  {si}  {csn} | {c8} {c9q} {c17}")
    return 0


# trace-bus bit positions (st string char index -> net), MSB-first:
#   0..5  = R16C8_Q5..Q0   6..11 = R16C9_Q5..Q0   12..13 = R17C14_Q1,Q0
T_R16C8 = {f"Q{j}": 5 - j for j in range(6)}     # Q5->0 ... Q0->5
T_R16C9 = {f"Q{j}": 6 + (5 - j) for j in range(6)}
T_R17C14 = {"Q1": 12, "Q0": 13}


def verify():
    """Check the extracted FSM relations against the captured trace."""
    rows = []
    with open(TRACE) as f:
        next(f)
        for line in f:
            p = line.split()
            if len(p) < 6 or not p[0][:1].isdigit():
                continue
            rows.append(p)
    if len(rows) < 2:
        print("no trace — run 'trace' first")
        return 1
    st = [r[5] for r in rows]
    si = [r[1] for r in rows]

    def bit(s, idx):
        return s[idx] if idx < len(s) else "?"

    fails = []

    def chk(name, cond, i):
        if not cond:
            fails.append((name, i))

    # 1) R17C14 2-bit counter: Q1 toggles every edge; Q0' = Q0 ^ Q1(prev)
    for i in range(1, len(st)):
        q1p, q0p = bit(st[i - 1], T_R17C14["Q1"]), bit(st[i - 1], T_R17C14["Q0"])
        q1, q0 = bit(st[i], T_R17C14["Q1"]), bit(st[i], T_R17C14["Q0"])
        if q1p in "01" and q1 in "01":
            chk("R17C14_Q1 toggle", q1 != q1p, i)
        if q0p in "01" and q1p in "01" and q0 in "01":
            chk("R17C14_Q0=Q0^Q1", q0 == ("1" if q0p != q1p else "0"), i)
    # 2) R16C8 shift register: Qk' = Q(k-1)(prev); Q0' = R16C9_Q3(prev)
    for i in range(1, len(st)):
        for k in range(1, 6):  # Q1..Q5 shift from previous lower stage
            cur = bit(st[i], T_R16C8[f"Q{k}"])
            prev = bit(st[i - 1], T_R16C8[f"Q{k-1}"])
            if cur in "01" and prev in "01":
                chk(f"R16C8_Q{k}=Q{k-1}", cur == prev, i)
        q0c = bit(st[i], T_R16C8["Q0"])
        q3p = bit(st[i - 1], T_R16C9["Q3"])
        if q0c in "01" and q3p in "01":
            chk("R16C8_Q0=R16C9_Q3", q0c == q3p, i)
    # 3) R16C9_Q3 = SI delayed one edge while Z=1 (Q0/Q1/Q2==0, LB21=0)
    for i in range(1, len(st)):
        z = all(bit(st[i - 1], T_R16C9[f"Q{j}"]) == "0" for j in (0, 1, 2))
        q3c = bit(st[i], T_R16C9["Q3"])
        sip = si[i - 1]
        if z and q3c in "01" and sip in "01":
            chk("R16C9_Q3=SI&Z", q3c == ("1" if sip == "1" else "0"), i)
    # 4) R16C9_Q4 = R16C8_Q5 delayed one edge (while Z=1)
    for i in range(1, len(st)):
        z = all(bit(st[i - 1], T_R16C9[f"Q{j}"]) == "0" for j in (0, 1, 2))
        q4c = bit(st[i], T_R16C9["Q4"])
        q5p = bit(st[i - 1], T_R16C8["Q5"])
        if z and q4c in "01" and q5p in "01":
            chk("R16C9_Q4=R16C8_Q5", q4c == q5p, i)

    print(f"verify: {len(rows)} edges, {len(fails)} relation violations")
    from collections import Counter
    fc = Counter(n for n, _ in fails)
    for name, cnt in fc.most_common():
        ex = [i for n, i in fails if n == name][:5]
        print(f"  FAIL {name}: {cnt}  (first at rows {ex})")
    if not fails:
        print("  ALL RELATIONS HOLD — FSM model confirmed:")
        print("    R17C14   = 2-bit up-counter (Q1 LSB, period 4)")
        print("    R16C8    = 6-stage shift register fed by R16C9_Q3")
        print("    R16C9_Q3 = SI delayed 1 edge (while Z=1)")
        print("    R16C9_Q4 = R16C8_Q5 delayed 1 edge (while Z=1)")
    return 1 if fails else 0


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else "extract"
    if cmd == "extract":
        extract()
    elif cmd == "trace":
        sys.exit(trace())
    elif cmd == "verify":
        sys.exit(verify())
    else:
        print(f"mode '{cmd}' not implemented yet")