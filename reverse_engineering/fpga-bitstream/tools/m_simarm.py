#!/usr/bin/env python3
"""Gate-level simulation of the 2C53T scope netlist to answer Stlkv's ask (a):
WHICH SPI register address+bit arms the capture engine (the run/CEA cone).

Method: iverilog on scope_unpacked.v + yosys gowin cells_sim.v + local stubs
(IBUF/OBUF/IDDRC/ODDRC/BSRAM). All global clock spines (GBx0 tile taps) are
dangling in the unpacked netlist (PLL not recovered) -> the TB force-drives
every tap of every family with one common clock. SPI (mode 3, MSB first) is
bit-banged on the SCLK/SI pads; IOR1B / IOB7B are driven per experiment.

Measured per window: BSRAM_0 CEA toggle count, write-address activity (ADA),
the re-arm AND (R6C16_LUT4_7) pulse count, the SI-sync flop Q, and the two
status output pads.

Windows: W1 = pins asserted, before SPI; W2 = after SPI writes.
Usage:
  python3 m_simarm.py build     # generate + compile
  python3 m_simarm.py run "+ior1b=1 +iob7b=1 +writes=0108,0203,0600,0700,08AD"
  python3 m_simarm.py matrix    # the full experiment matrix
"""
import os, re, subprocess, sys
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
NET = os.path.join(HERE, "m5", "scope_unpacked.v")
BUILD = os.path.join(HERE, "m5", "simarm")
CELLS = os.path.join(HERE, "oss-cad-suite", "share", "yosys", "gowin", "cells_sim.v")
IVERILOG = os.path.join(HERE, "oss-cad-suite", "bin", "iverilog")
VVP = os.path.join(HERE, "oss-cad-suite", "bin", "vvp")

txt = open(NET).read()
norm = lambda w: w[1:] if w.startswith("`") else w

# ---- module ports ----
m = re.search(r"module top\((.*?)\);", txt, re.S)
ports = [p.strip() for p in m.group(1).split(",")]
inputs = set(re.findall(r"^input (\S+);", txt, re.M))
outputs = set(re.findall(r"^output (\S+);", txt, re.M))
inouts = set(re.findall(r"^inout (\S+);", txt, re.M))

# ---- GB spine taps (all dangling; force-drive every one) ----
alias = {a: norm(b) for a, b in re.findall(r"^`define\s+(\S+)\s+(\S+)", txt, re.M)}
assign_src = {norm(d): norm(s) for d, s in re.findall(r"^assign\s+(\S+)\s*=\s*(\S+?);", txt, re.M)}
gbnets = set()
for net in set(list(alias.values()) + list(assign_src.values()) + list(alias.keys()) + list(assign_src.keys())):
    if re.match(r"R\d+C\d+_GB\d+$", net):
        gbnets.add(net)
# also GB taps referenced directly in instance bodies
for v in re.findall(r"\.\w+\((`?\w+)\)", txt):
    v = norm(v)
    if re.match(r"R\d+C\d+_GB\d+$", v):
        gbnets.add(v)
gbnets = sorted(gbnets)

# ---- nets to monitor ----
insts = re.findall(r"^([A-Z][A-Z0-9_]*)\s+(\S+)\s*\((.*?)\);", txt, re.S | re.M)
cports = {}
for t, n, b in insts:
    cports[(t, n)] = dict((p, norm(v)) for p, v in re.findall(r"\.(\w+)\(([^)]*)\)", b) if v.strip())
armand = cports[("LUT4", "R6C16_LUT4_7")]["F"]          # re-arm AND output
siq = cports[("DFFCE", "R16C9_DFFE_3")]["Q"]            # SI-sync flop Q
bs0 = cports[("BSRAM", "BSRAM_0")]
cea0 = bs0["CEA"]
ada = [bs0.get(f"ADA{i}") for i in (6, 7, 8)]           # write-address activity
PINS = dict(SCLK="R19C5_IA", SI="R19C18_IB", CSN="R19C18_IA",
            IOR1B="R1C20_IB", IOB7B="R19C7_IB",
            SO="R19C5_IOB", DRDY="R13C20_OA", HSK="R1C20_OA")

def gen():
    os.makedirs(BUILD, exist_ok=True)
    # ---------- primitive stubs ----------
    # prune ALU out of cells_sim (netlist ALUs carry an extra I2 port apicula
    # emits for the tile C wire; re-declare ALU with I2 accepted-but-ignored)
    cells = open(CELLS).read()
    malu = re.search(r"module ALU .*?endmodule", cells, re.S)
    alu_body = malu.group(0)
    pruned = cells.replace(alu_body, "// ALU moved to prims_extra.v with I2 port\n")
    # strip specify blocks; add a small inertial delay to LUT4/MUX2 outputs to
    # break zero-delay combinational loops (unrecognized latches oscillate at t=0)
    pruned = re.sub(r"\bspecify\b.*?\bendspecify\b", "", pruned, flags=re.S)
    pruned = pruned.replace("assign F = I0 ? s1[1] : s1[0];",
                            "assign #0.2 F = I0 ? s1[1] : s1[0];")
    pruned = pruned.replace("module MUX2 (O, I0, I1, S0);\n  input I0,I1;\n  input S0;\n  output O;\n\n\n\n  assign O = S0 ? I1 : I0;",
                            "module MUX2 (O, I0, I1, S0);\n  input I0,I1;\n  input S0;\n  output O;\n  assign #0.2 O = S0 ? I1 : I0;")
    pruned = "`timescale 1ns/1ps\n" + pruned
    open(os.path.join(BUILD, "cells_sim_pruned.v"), "w").write(pruned)
    alu_patched = alu_body.replace("module ALU (SUM, COUT, I0, I1, I3, CIN);",
                                   "module ALU (SUM, COUT, I0, I1, I2, I3, CIN);\ninput I2;")
    with open(os.path.join(BUILD, "prims_extra.v"), "w") as f:
        f.write(alu_patched + "\n")
        f.write("// stubs for primitives absent from yosys gowin cells_sim.v\n")
        # BSRAM: permissive dual-port model; port A write, port B read (registered)
        pl = cports[("BSRAM", "BSRAM_0")].keys()
        allports = sorted(set(pl))
        outs = [p for p in allports if p.startswith("DO")]
        ins = [p for p in allports if not p.startswith("DO")]
        f.write("module BSRAM(\n")
        f.write(",\n".join([f"  output reg {p}" for p in outs] + [f"  input {p}" for p in ins]))
        f.write(");\n")
        f.write("""
  reg [17:0] mem [0:16383];
  wire [13:0] wa = {ADA13,ADA12,ADA11,ADA10,ADA9,ADA8,ADA7,ADA6,ADA5,ADA4,ADA3,ADA2,ADA1,ADA0};
  wire [13:0] ra = {ADB13,ADB12,ADB11,ADB10,ADB9,ADB8,ADB7,ADB6,ADB5,ADB4,ADB3,ADB2,ADB1,ADB0};
  wire [17:0] wd = {DIA17,DIA16,DIA15,DIA14,DIA13,DIA12,DIA11,DIA10,DIA9,DIA8,DIA7,DIA6,DIA5,DIA4,DIA3,DIA2,DIA1,DIA0};
  integer i; initial begin for (i=0;i<16384;i=i+1) mem[i]=0; end
  always @(posedge CLKA) if (CEA===1'b1 && WREA===1'b1) mem[wa] <= wd;
  reg [17:0] rq; initial rq=0;
  always @(posedge CLKB) if (CEB!==1'b0) rq <= mem[ra];
  always @* begin
    {DOB17,DOB16,DOB15,DOB14,DOB13,DOB12,DOB11,DOB10,DOB9,DOB8,DOB7,DOB6,DOB5,DOB4,DOB3,DOB2,DOB1,DOB0} = rq;
    {DOA17,DOA16,DOA15,DOA14,DOA13,DOA12,DOA11,DOA10,DOA9,DOA8,DOA7,DOA6,DOA5,DOA4,DOA3,DOA2,DOA1,DOA0} = 18'b0;
""")
        # DO0..DO35 mirror {DOA,DOB}
        for i in range(36):
            src = f"DOB{i}" if i < 18 else f"DOA{i-18}"
            f.write(f"    DO{i} = {src};\n")
        f.write("  end\nendmodule\n")

    # ---------- testbench ----------
    with open(os.path.join(BUILD, "tb_arm.v"), "w") as f:
        f.write("`timescale 1ns/1ps\nmodule tb;\n  reg clk=0; always #5 clk=~clk;\n")
        for p in sorted(inputs):
            f.write(f"  reg {p} = 0;\n")
        for p in sorted(outputs):
            f.write(f"  wire {p};\n")
        for p in sorted(inouts):
            f.write(f"  wire {p};\n  pullup({p});\n")
        conn = ", ".join(f".{p}({p})" for p in ports)
        f.write(f"  top dut({conn});\n")
        # force every GB tap to clk
        f.write("  initial begin\n")
        for g in gbnets:
            f.write(f"    force dut.{g} = clk;\n")
        f.write("  end\n")
        # SPI mode 3 bit-bang, MSB first; SCLK idles HIGH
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

  // activity counters
  integer cea_n=0, ada_n=0, and_n=0, drdy_n=0;
  always @(dut.{cea0}) cea_n = cea_n+1;
  always @(dut.{ada[0]}) ada_n = ada_n+1;
  always @(posedge dut.{armand}) and_n = and_n+1;
  always @({PINS['DRDY']}) drdy_n = drdy_n+1;
  task report(input [127:0] tag); begin
    $display("[%0s] cea=%0d ada=%0d armAND=%0d drdy=%0d siQ=%b drdyV=%b hsk=%b",
      tag, cea_n, ada_n, and_n, drdy_n, dut.{siq}, {PINS['DRDY']}, {PINS['HSK']});
    cea_n=0; ada_n=0; and_n=0; drdy_n=0;
  end endtask

  integer k;
  reg [1023:0] wstr; reg [15:0] w;
  integer nw;
  reg [15:0] wlist [0:15];
  initial begin
    if ($test$plusargs("vcd")) begin $dumpfile("simarm.vcd"); $dumpvars(1, tb); end
    // parse +writes=AABB,CCDD,...
    nw = 0;
    if ($value$plusargs("writes=%s", wstr)) begin : parsw
      integer ci, nib, cur, nnib;
      cur = 0; nnib = 0;
      for (ci = 1023; ci >= 0; ci = ci - 8) begin
        nib = (wstr >> ci) & 8'hFF;
        if (nib >= "0" && nib <= "9") begin cur = (cur<<4) | (nib-"0"); nnib=nnib+1; end
        else if (nib >= "a" && nib <= "f") begin cur = (cur<<4) | (nib-"a"+10); nnib=nnib+1; end
        else if (nib >= "A" && nib <= "F") begin cur = (cur<<4) | (nib-"A"+10); nnib=nnib+1; end
        else if (nib == ",") begin wlist[nw]=cur[15:0]; nw=nw+1; cur=0; nnib=0; end
        if (nnib == 4) begin wlist[nw]=cur[15:0]; nw=nw+1; cur=0; nnib=0; end
      end
    end
    #2000;  // settle, pins deasserted
    report("W0-idle");
    if ($test$plusargs("ior1b")) {PINS['IOR1B']} = 1;
    if ($test$plusargs("iob7b")) {PINS['IOB7B']} = 1;
    if ($test$plusargs("sihold")) {PINS['SI']} = 1;
    #30000;
    report("W1-pins");
    for (k=0;k<nw;k=k+1) spi_frame(wlist[k][15:8], wlist[k][7:0]);
    if ($test$plusargs("siafter")) {PINS['SI']} = 1;
    #50000;
    report("W2-postspi");
    if ($test$plusargs("read03")) begin : rd03
      integer bi; reg [39:0] rx; rx = 0;
      {PINS['CSN']} = 0; #200; spi_byte(8'h03);
      for (bi = 39; bi >= 0; bi = bi - 1) begin
        {PINS['SCLK']} = 0; {PINS['SI']} = 0; #100;
        {PINS['SCLK']} = 1; rx[bi] = {PINS['SO']}; #100;
      end
      #200; {PINS['CSN']} = 1; #400;
      $display("[read03] rx=%h", rx);
      if ($test$plusargs("siafter")) {PINS['SI']} = 1;
    end
    #50000;
    report("W3-late");
    $finish;
  end
endmodule
""")
    r = subprocess.run([IVERILOG, "-g2005", "-o", os.path.join(BUILD, "simarm.vvp"),
                        os.path.join(BUILD, "prims_extra.v"), os.path.join(BUILD, "cells_sim_pruned.v"), NET,
                        os.path.join(BUILD, "tb_arm.v")],
                       capture_output=True, text=True)
    print(r.stdout[-3000:] if r.stdout else "", r.stderr[-3000:] if r.stderr else "")
    return r.returncode

def run(args):
    r = subprocess.run([VVP, os.path.join(BUILD, "simarm.vvp")] + args.split(),
                       capture_output=True, text=True, cwd=BUILD)
    out = "\n".join(l for l in r.stdout.splitlines() if l.startswith("["))
    print(out or r.stdout[-2000:], r.stderr[-500:] if r.stderr.strip() else "")
    return out

FULL = "0108,0203,0600,0700,08ad"
def matrix():
    print("### pins x writes matrix")
    for tag, a in [
        ("none/none  no-spi", ""),
        ("run/en     no-spi", "+ior1b +iob7b"),
        ("none/none  5 writes", f"+writes={FULL}"),
        ("run/en     5 writes", f"+ior1b +iob7b +writes={FULL}"),
        ("run only   5 writes", f"+ior1b +writes={FULL}"),
        ("en only    5 writes", f"+iob7b +writes={FULL}"),
    ]:
        print(f"--- {tag}"); run(a)
    print("### single-write isolation (run/en held)")
    for w in FULL.split(","):
        print(f"--- write {w}"); run(f"+ior1b +iob7b +writes={w}")

if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else "build"
    if cmd == "build": sys.exit(gen())
    elif cmd == "run": run(sys.argv[2])
    elif cmd == "matrix": matrix()
