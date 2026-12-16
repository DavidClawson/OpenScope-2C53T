#!/usr/bin/env python3
"""m_capture.py — full capture-path gate-level sim of the 2C53T scope netlist.

Extends m_simarm.py (arm-cone experiments) toward the fpga_gateware_plan.md §8.3
"executable spec": fake ADC samples in -> arm writes -> BSRAM capture -> SPI
readout, all on the unpacked stock netlist.

What m_simarm established and this reuses verbatim: iverilog on
scope_unpacked.v + pruned yosys gowin cells_sim.v, every GB clock-spine tap
force-driven from one common clock (PLL not unpacked), SPI mode-3 bit-bang on
the SCLK/SI/CSN pads, IOR1B(PB11)/IOB7B(PC6) held per experiment.

What this adds:
  * Behavioral IDDRC/ODDRC models — the yosys cells_sim.v versions are EMPTY
    STUBS (no behavior), which was fine for the arm cone but means every prior
    sim ran with the ADC front-end outputting Z. Here Q0/Q1 really sample D on
    both clock edges.
  * ADC stimulus playback: left-edge pads (8, BSRAM_0 channel) and right-edge
    pads (7, BSRAM_3 channel) driven from .mem files, one new sample per clock
    HALF-period (DDR), offset 2.5 ns from the sampling edge.
  * Post-run $writememh dumps of all four BSRAM stub memories -> bsram{0..3}.hex.
  * Optional SPI bulk read (+readop=04, +rdbytes=N) capturing SO -> readout.hex.
  * A waveform generator (`wave` subcommand) and a `check` pass that scores the
    BSRAM dumps against the stimulus under simple bit-lane hypotheses.

Pad order convention (bit i of a stimulus byte -> pad i); the REAL bit order is
unknown — use `wave walk` (walking-one) and `check` to discover it:
  left  bit0..7: R6C1_IA  R6C1_IB  R11C1_IA R11C1_IB R15C1_IA R15C1_IB R17C1_IA R17C1_IB
  right bit0..6: R3C20_IA R3C20_IB R5C20_IA R5C20_IB R11C20_IA R11C20_IB R13C20_IB

Usage:
  python3 m_capture.py wave ramp|sine|walk|glitch|const:VAL
  python3 m_capture.py build
  python3 m_capture.py run  ["+plusargs ..."]     # default: arm + play + dump
  python3 m_capture.py check
Caveats: clock tree is faked (single domain), so structural/dataflow results are
trustworthy, absolute timing is not — same caveat as every m_simarm result.
"""
import math
import os
import re
import subprocess
import sys

import m_simarm as A          # netlist parse: ports/inputs/outputs/gbnets/cports/PINS

HERE = os.path.dirname(os.path.abspath(__file__))
BUILD = os.path.join(HERE, "m5", "simcap")
ARM_BUILD = os.path.join(HERE, "m5", "simarm")
NET = A.NET
IVERILOG, VVP = A.IVERILOG, A.VVP

# capture-enable flop Q nets (fpga-arm-register-netlist finding, 2026-08-12):
# the armed state the SPI writes are supposed to reach. The SPI address decode
# is NOT simulable (clock tree faked), so +force_arm forces these directly.
ARM_FLOP_QS = ["R13C8_Q4", "R14C8_Q2", "R15C9_Q0", "R15C9_Q2", "R14C9_Q3"]

# Bit order DISCOVERED via ramp capture (2026-08-13): tiles top-to-bottom on
# the left edge carry MSB->LSB, i.e. R6C1_IA = D7 ... R17C1_IB = D0. With this
# order a ramp stimulus comes back linear in BSRAM (see check()).
LEFT_PADS = ["R17C1_IB", "R17C1_IA", "R15C1_IB", "R15C1_IA",
             "R11C1_IB", "R11C1_IA", "R6C1_IB", "R6C1_IA"]      # D0..D7
# Right edge assumed same convention (D0 at the bottom tile); UNVERIFIED until
# a CH2 run — only 7 DDR pads here, so it may be D7..D1 instead of D6..D0.
RIGHT_PADS = ["R13C20_IB", "R11C20_IB", "R11C20_IA", "R5C20_IB",
              "R5C20_IA", "R3C20_IB", "R3C20_IA"]               # D0..D6 (?)
NSAMP = 1024  # stimulus depth; playback loops it

# ---------------------------------------------------------------- waveforms
def gen_wave(kind):
    """Emit adc_left.mem (8-bit) and adc_right.mem (7-bit)."""
    left, right = [], []
    if kind == "ramp":
        left = [i & 0xFF for i in range(NSAMP)]
        right = [(i >> 1) & 0x7F for i in range(NSAMP)]
    elif kind == "sine":
        left = [int(127.5 + 127.5 * math.sin(2 * math.pi * 8 * i / NSAMP)) & 0xFF
                for i in range(NSAMP)]
        right = [int(63.5 + 63.5 * math.sin(2 * math.pi * 3 * i / NSAMP)) & 0x7F
                 for i in range(NSAMP)]
    elif kind == "walk":
        # one pad at a time, 64 samples each; pad = i//64 (bit-lane discovery)
        left = [1 << ((i // 64) % 8) for i in range(NSAMP)]
        right = [1 << ((i // 64) % 7) for i in range(NSAMP)]
    elif kind == "glitch":
        # steady mid-scale with a 3-sample spike every 256 samples
        left = [(0xE0 if i % 256 in (128, 129, 130) else 0x80) for i in range(NSAMP)]
        right = [(0x70 if i % 256 in (128, 129, 130) else 0x40) for i in range(NSAMP)]
    elif kind.startswith("const:"):
        v = int(kind.split(":")[1], 0)
        left = [v & 0xFF] * NSAMP
        right = [v & 0x7F] * NSAMP
    else:
        sys.exit(f"unknown wave kind: {kind}")
    os.makedirs(BUILD, exist_ok=True)
    for name, data in (("adc_left.mem", left), ("adc_right.mem", right)):
        with open(os.path.join(BUILD, name), "w") as f:
            f.write("\n".join(f"{v:02x}" for v in data) + "\n")
    print(f"wrote {kind}: {BUILD}/adc_left.mem adc_right.mem ({NSAMP} samples)")

# ---------------------------------------------------------------- build
def gen():
    os.makedirs(BUILD, exist_ok=True)
    pruned_src = os.path.join(ARM_BUILD, "cells_sim_pruned.v")
    extra_src = os.path.join(ARM_BUILD, "prims_extra.v")
    if not (os.path.exists(pruned_src) and os.path.exists(extra_src)):
        print("m_simarm build products missing — running `m_simarm.py build` first")
        if A.gen():
            sys.exit(1)
    # strip the empty IDDRC/ODDRC stubs from the pruned cells file; we supply
    # behavioral versions below (duplicate module defs are an iverilog error)
    cells = open(pruned_src).read()
    for mod in ("IDDRC", "ODDRC"):
        cells = re.sub(rf"(\(\* blackbox \*\)\s*)?module {mod}\(.*?endmodule",
                       f"// {mod} moved to prims_cap.v (behavioral)\n",
                       cells, flags=re.S)
    open(os.path.join(BUILD, "cells_sim_capture.v"), "w").write(cells)

    with open(os.path.join(BUILD, "prims_cap.v"), "w") as f:
        f.write(open(extra_src).read())  # patched ALU + behavioral BSRAM
        f.write("""
// behavioral DDR I/O (yosys gowin cells_sim.v versions are empty stubs)
module IDDRC(D, CLK, CLEAR, Q0, Q1);
  input D, CLK, CLEAR;
  output reg Q0, Q1;
  parameter Q0_INIT = 1'b0;
  parameter Q1_INIT = 1'b0;
  reg f;
  initial begin Q0 = Q0_INIT; Q1 = Q1_INIT; f = 0; end
  always @(negedge CLK or posedge CLEAR)
    if (CLEAR) f <= 0; else f <= D;
  always @(posedge CLK or posedge CLEAR)
    if (CLEAR) begin Q0 <= 0; Q1 <= 0; end
    else begin Q0 <= D; Q1 <= f; end
endmodule

module ODDRC(D0, D1, CLEAR, TX, CLK, Q0, Q1);
  input D0, D1, CLEAR, TX, CLK;
  output reg Q0;
  output Q1;
  parameter TXCLK_POL = 0;
  parameter INIT = 0;
  initial Q0 = 0;
  always @(posedge CLK or posedge CLEAR) if (CLEAR) Q0 <= 0; else Q0 <= D0;
  always @(negedge CLK) if (!CLEAR) Q0 <= D1;
  assign Q1 = TX;
endmodule
""")

    # ---------- BSRAM macro-internal connection fix ----------
    # gowin_unpack emits alias nets (R10C2_BSRAMADA0C4 etc.) for BSRAM pins
    # whose real wire lives in the macro's 2nd/3rd tile, but never emits the
    # assign uniting them — so 8 of 14 write-address bits (and more) dangle at
    # z. The chipdb's Himbaechel nodes hold the authoritative alias->real
    # mapping (extracted to m5/bsram_alias_map.json by the one-shot script in
    # the session log; re-extract with chipdb.load_chipdb + db.nodes if lost).
    # Direction: input ports (ADA/DI/...) alias <= real; DO outputs real <= alias.
    import json
    amap_path = os.path.join(HERE, "m5", "bsram_alias_map.json")
    amap = json.load(open(amap_path)) if os.path.exists(amap_path) else {}
    netlist_txt2 = open(NET).read()
    have_assign = set(re.findall(r"^assign (\S+) =", netlist_txt2, re.M))
    # alias nets are implicit wires (declared only by port-connection use),
    # so filter on "token appears anywhere in the netlist" instead of `wire`
    declared = set(re.findall(r"\b(R\d+C\d+_\w+)\b", netlist_txt2))
    fixes, skipped = [], []
    for (t, _n), pp in A.cports.items():
        if t != "BSRAM":
            continue
        for port, netv in pp.items():
            if netv in amap:
                real = amap[netv]
                if port.startswith("DO"):
                    dst, src = real, netv
                else:
                    dst, src = netv, real
                if dst in have_assign:
                    skipped.append((dst, src))
                    continue
                if dst not in declared or src not in declared:
                    # real wire not in the netlist at all => nothing consumes
                    # it (dead DO bit) — no fix needed
                    skipped.append((dst, src))
                    continue
                have_assign.add(dst)
                fixes.append((dst, src, port))
    print(f"BSRAM alias fixes: {len(fixes)} forces "
          f"({len(skipped)} skipped, already driven)")

    # ---------- testbench ----------
    P = A.PINS
    bs = {i: A.cports[("BSRAM", f"BSRAM_{i}")] for i in range(4)}
    with open(os.path.join(BUILD, "tb_cap.v"), "w") as f:
        f.write("`timescale 1ns/1ps\nmodule tb;\n  reg clk=0; always #5 clk=~clk;\n")
        for p in sorted(A.inputs):
            f.write(f"  reg {p} = 0;\n")
        for p in sorted(A.outputs):
            f.write(f"  wire {p};\n")
        for p in sorted(A.inouts):
            f.write(f"  wire {p};\n  pullup({p});\n")
        conn = ", ".join(f".{p}({p})" for p in A.ports)
        f.write(f"  top dut({conn});\n")
        f.write("  initial begin\n")
        for g in A.gbnets:
            f.write(f"    force dut.{g} = clk;\n")
        f.write("  end\n")

        # UNPACK ARTIFACT FIX: 760 tile LSR nets are `assign ... = VCC` — the
        # apicula idiom for "LSR not routed / unused". But cells_sim CLEAR /
        # PRESET semantics are active-high, so every DFF/DL/IDDRC wired to a
        # VCC-tied LSR was PERMANENTLY RESET in all sims to date (incl. the
        # ADC IDDRCs: R6C1_LSR0=VCC held the front end cleared). Force those
        # nets low — EXCEPT nets feeding BSRAM/RAM16 ports, where VCC is a
        # meaningful tie (e.g. WREA=VCC = write always enabled).
        netlist_txt = open(NET).read()
        vcc_lsr = set(re.findall(r"^assign (R\d+C\d+_LSR\d) = VCC;",
                                 netlist_txt, re.M))
        keep = set()
        for (t, _n), pp in A.cports.items():
            if t in ("BSRAM", "RAM16SDP4", "RAM16S4"):
                keep |= set(pp.values())
        forced = sorted(vcc_lsr - keep)
        f.write(f"  // {len(forced)} VCC-tied LSR nets neutralized "
                f"({len(vcc_lsr & keep)} kept: BSRAM/RAM16 ties)\n")
        f.write("  initial if (!$test$plusargs(\"keep_lsr\")) begin\n")
        for n in forced:
            f.write(f"    force dut.{n} = 1'b0;\n")
        f.write("  end\n")

        # missing BSRAM macro-internal pips (see gen() comment above):
        # continuous force = the assign gowin_unpack should have emitted
        f.write(f"  // {len(fixes)} BSRAM macro-internal pips restored\n")
        f.write("  initial begin\n")
        for dst, src, port in fixes:
            f.write(f"    force dut.{dst} = dut.{src}; // {port}\n")
        f.write("  end\n")

        # ADC playback: one new sample per clock half-period, 2.5ns after edge
        f.write(f"""
  reg [7:0] lmem [0:{NSAMP-1}];
  reg [7:0] rmem [0:{NSAMP-1}];
  integer lidx = 0;
  reg playing = 0;
  reg [7:0] lcur, rcur;
  always @(clk) if (playing) begin
    #2.5;
    lcur = lmem[lidx % {NSAMP}];
    rcur = rmem[lidx % {NSAMP}];
""")
        for i, pad in enumerate(LEFT_PADS):
            f.write(f"    {pad} = lcur[{i}];\n")
        for i, pad in enumerate(RIGHT_PADS):
            f.write(f"    {pad} = rcur[{i}];\n")
        f.write("    lidx = lidx + 1;\n  end\n")

        # SPI mode-3 bit-bang (same shape as m_simarm)
        f.write(f"""
  initial {P['SCLK']} = 1;
  initial {P['CSN']} = 1;
  task spi_byte(input [7:0] b); integer i; begin
    for (i=7;i>=0;i=i-1) begin
      {P['SCLK']} = 0; {P['SI']} = b[i]; #100;
      {P['SCLK']} = 1; #100;
    end
  end endtask
  task spi_frame(input [7:0] a, input [7:0] v); begin
    {P['CSN']} = 0; #200; spi_byte(a); spi_byte(v); #200; {P['CSN']} = 1; #400;
  end endtask
  task spi_read_byte(output [7:0] b); integer i; begin
    for (i=7;i>=0;i=i-1) begin
      {P['SCLK']} = 0; {P['SI']} = 0; #100;
      {P['SCLK']} = 1; b[i] = {P['SO']}; #100;
    end
  end endtask
""")
        # live probes: BSRAM_0 write port assembled + one IDDRC's outputs
        def _net(e):
            return ("1'b1" if e == "VCC"
                    else "1'b0" if e in ("VSS", "GND") else f"dut.{e}")
        dia0 = "{" + ", ".join(_net(bs[0][f"DIA{i}"]) for i in range(17, -1, -1)) + "}"
        ada0 = "{" + ", ".join(_net(bs[0][f"ADA{i}"]) for i in range(13, -1, -1)) + "}"
        iq = A.cports[("IDDRC", "R6C1_IDDRC_A")]
        f.write(f"  wire [17:0] dia0w = {dia0};\n")
        f.write(f"  wire [13:0] ada0w = {ada0};\n")
        f.write(f"  wire cea0w = dut.{bs[0]['CEA']};\n")
        f.write(f"  wire iq0w = dut.{iq['Q0']}, iq1w = dut.{iq['Q1']};\n")

        # activity counters: CEA + write-address LSB of each BSRAM, DRDY
        f.write("  integer drdy_n=0;\n")
        f.write(f"  always @({P['DRDY']}) drdy_n = drdy_n+1;\n")
        for i in range(4):
            f.write(f"  integer cea{i}_n=0, ada{i}_n=0;\n")
            f.write(f"  always @(dut.{bs[i]['CEA']}) cea{i}_n = cea{i}_n+1;\n")
            f.write(f"  always @(dut.{bs[i]['ADA0']}) ada{i}_n = ada{i}_n+1;\n")
        f.write("""
  task report(input [127:0] tag); begin
    $display("[%0s] cea=%0d/%0d/%0d/%0d ada=%0d/%0d/%0d/%0d drdy=%0d drdyV=%b hsk=%b",
""")
        f.write(f"""      tag, cea0_n, cea1_n, cea2_n, cea3_n,
      ada0_n, ada1_n, ada2_n, ada3_n, drdy_n, {P['DRDY']}, {P['HSK']});
""")
        f.write("".join(f"    cea{i}_n=0; ada{i}_n=0; " for i in range(4)))
        f.write("drdy_n=0;\n  end endtask\n")

        # main sequence
        force_arm_lines = "\n".join(f"      force dut.{q} = 1'b1;"
                                    for q in ARM_FLOP_QS)
        f.write(f"""
  integer k, nw, capns, rb, nrd;
  reg force_done;
  reg [1023:0] wstr; reg [15:0] wlist [0:15];
  reg [7:0] rxb; reg [7:0] rop;
  integer fout;
  initial begin
    if ($test$plusargs("vcd")) begin $dumpfile("simcap.vcd"); $dumpvars(1, tb); end
    $readmemh("adc_left.mem", lmem);
    $readmemh("adc_right.mem", rmem);
    // parse +writes=AABB,CCDD,... (default = stock's five arm writes)
    nw = 0;
    if (!$value$plusargs("writes=%s", wstr)) wstr = "0108,0203,0600,0700,08ad";
    begin : parsw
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
    if (!$value$plusargs("capns=%d", capns)) capns = 200000;

    #2000; report("W0-idle");
    if (!$test$plusargs("noior1b")) {P['IOR1B']} = 1;
    if (!$test$plusargs("noiob7b")) {P['IOB7B']} = 1;
    playing = 1;                      // ADC free-runs from here, like real HW
    #30000; report("W1-pins+adc");
    for (k=0;k<nw;k=k+1) spi_frame(wlist[k][15:8], wlist[k][7:0]);
    if ($test$plusargs("force_arm")) begin
{force_arm_lines}
      $display("[force_arm] capture-enable flops forced HIGH");
    end
    // CH1 CEA final gate (R13C2_LUT4_3, INIT 0x3300) = R13C4_Q2 & ~R13C3_Q2:
    // run flop AND NOT done/halt flop (both DFFPE, preset to blocked).
    // +force_run forces that state pair = capture engine running, CH1.
    if ($test$plusargs("force_run")) begin
      force dut.R13C4_Q2 = 1'b1;
      force dut.R13C3_Q2 = 1'b0;
      $display("[force_run] CH1 run=1 done=0 forced");
    end
    // M51: CH2 CEA gate decoded = R13C4_Q2 & ~R6C17_Q0 — SAME run flop as
    // CH1, separate inhibit flop DFFPE:R6C17_DFFE_0 (GB20/capture domain,
    // preset via routed X05); gate LUT R11C17_LUT4_1 INIT 0x0f00 under
    // idx=I0+2I1+4I2+8I3 with I0=I1=VCC. force_ch2 opens CH2 like force_run
    // opens CH1; semantic label (done? busy?) stays [H] until proven.
    if ($test$plusargs("force_ch2")) begin
      force dut.R6C17_Q0 = 1'b0;
      $display("[force_ch2] CH2 inhibit flop R6C17_Q0 forced LOW");
    end
    // M52: floating-lane liveness probes — static analysis says CH1.DIA17 and
    // CH2.DIA7/16/17 terminate at undriven stub nets (R10C3_F0 / R1C20_Q4,Q5 /
    // R10C18_F0), yet the Aug CH1 dump shows bit17 as clean constant 0 while
    // CH2 shows z. This monitor captures what the SIM actually resolves.
    force_done = 1;                 // M54: slot-tracer anchor (post-force)
    report("W2-postwrites");
    for (k=0;k<8;k=k+1) begin
      #(capns/8);
      $display("[trace] t=%0t cea0=%b ada=%h dia=%h iddrQ=%b%b D=%b clk=%b clr=%b lidx=%0d lcur=%h",
               $time, cea0w, ada0w, dia0w, iq0w, iq1w,
               dut.{iq['D']}, dut.{iq['CLK']}, dut.{iq['CLEAR']}, lidx, lcur);
    end
    report("W3-captured");
    $writememh("bsram0.hex", dut.BSRAM_0.mem);
    $writememh("bsram1.hex", dut.BSRAM_1.mem);
    $writememh("bsram2.hex", dut.BSRAM_2.mem);
    $writememh("bsram3.hex", dut.BSRAM_3.mem);
    // optional SPI bulk read: +readop=04 +rdbytes=64
    rop = 0;
    if ($value$plusargs("readop=%h", rop)) begin
      if (!$value$plusargs("rdbytes=%d", nrd)) nrd = 64;
      fout = $fopen("readout.hex", "w");
      {P['CSN']} = 0; #200; spi_byte(rop);
      for (rb = 0; rb < nrd; rb = rb + 1) begin
        spi_read_byte(rxb);
        $fdisplay(fout, "%02x", rxb);
        if (rb < 16) $display("[read%02h] byte%0d = %02x", rop, rb, rxb);
      end
      #200; {P['CSN']} = 1; #400;
      $fclose(fout);
      report("W4-postread");
    end
    $finish;
  end

  // M52 lane-liveness monitor (module-level, parallel to main sequence)
  initial begin : lanemon
    integer lt;
    lt = 0;
    #45000;
    while (lt < 6) begin
      #40000;
      $display("[lanes t+%0dus] CH1: F0=%b D3=%b pin17=%b | CH2: Q4=%b Q5=%b pin7=%b pin16=%b pin17=%b D3=%b F0src=%b | M52: p4=%b p5=%b p6=%b iddrQ(R5C20A)=%b%b iddrQ(R3C20B)=%b%b",
               45 + lt * 40, dut.R10C3_F0, dut.R10C3_D3, dut.BSRAM_0.DIA17,
               dut.R1C20_Q4, dut.R1C20_Q5, dut.BSRAM_3.DIA7, dut.BSRAM_3.DIA16,
               dut.BSRAM_3.DIA17, dut.R10C18_D3, dut.R10C17_BSRAMDO6F0,
               dut.BSRAM_3.DIA4, dut.BSRAM_3.DIA5, dut.BSRAM_3.DIA6,
               dut.R5C20_F4, dut.R5C20_F5, dut.R3C20_Q4, dut.R3C20_Q5);
      lt = lt + 1;
    end
  end

  // M54 slot tracer: +trace_slots logs every posedge during the CH1 write
  // window — sample timeline (lidx/lcur/rcur) beside BSRAM_0 write-port
  // state and ALL 16 left-edge IDDRC Q outputs, enabling offline per-bit
  // latency/pad attribution (the pair-jump question from M53a/M53b).
  initial begin : slotlog
    integer sl;
    if ($test$plusargs("trace_slots")) begin
      sl = 0;
      // anchor: main sequence sets force_done AFTER all forces land.
      // (An earlier flop-value anchor misfired at t=76ns: the natural
      //  pre-force state already reads (1,0) — filed as an observation.)
      wait (force_done === 1'b1);
      repeat (4) @(posedge clk);         // one clean write period settle
      while (sl < 4000) begin
        @(posedge clk); #1;
        $display("[slot %0d] t=%0t lidx=%0d lcur=%02x rcur=%02x cea0=%b ada=%04h dia=%05x | q=r6:%b%b%b%b r11:%b%b%b%b r15:%b%b%b%b r17:%b%b%b%b",
                 sl, $time, lidx, lcur, rcur, cea0w, ada0w, dia0w,
                 dut.R6C1_F4, dut.R6C1_F5, dut.R6C1_Q4, dut.R6C1_Q5,
                 dut.R11C1_F4, dut.R11C1_F5, dut.R11C1_Q4, dut.R11C1_Q5,
                 dut.R15C1_F4, dut.R15C1_F5, dut.R15C1_Q4, dut.R15C1_Q5,
                 dut.R17C1_F4, dut.R17C1_F5, dut.R17C1_Q4, dut.R17C1_Q5);
        sl = sl + 1;
      end
    end
  end
endmodule
""")
    r = subprocess.run([IVERILOG, "-g2005", "-o", os.path.join(BUILD, "simcap.vvp"),
                        os.path.join(BUILD, "prims_cap.v"),
                        os.path.join(BUILD, "cells_sim_capture.v"), NET,
                        os.path.join(BUILD, "tb_cap.v")],
                       capture_output=True, text=True)
    print(r.stdout[-3000:] if r.stdout else "", r.stderr[-3000:] if r.stderr else "")
    return r.returncode

# ---------------------------------------------------------------- run/check
def run(args=""):
    r = subprocess.run([VVP, os.path.join(BUILD, "simcap.vvp")] + args.split(),
                       capture_output=True, text=True, cwd=BUILD)
    out = "\n".join(l for l in r.stdout.splitlines() if l.startswith("["))
    print(out or r.stdout[-2000:], r.stderr[-500:] if r.stderr.strip() else "")
    return out

def _load_hex(path, width_words=None):
    # NB: $writememh emits `// 0x00000010` address comments — strip comments
    # BEFORE tokenizing (int("0x10",16) parses, so comments poison the data)
    vals = []
    for line in open(path):
        line = line.split("//")[0].strip()
        if not line or line.startswith("@"):
            continue
        try:
            vals.append(int(line, 16))
        except ValueError:
            vals.append(None)   # xxx entries
    return vals

def check():
    stim = _load_hex(os.path.join(BUILD, "adc_left.mem"))
    for i in range(4):
        p = os.path.join(BUILD, f"bsram{i}.hex")
        if not os.path.exists(p):
            print(f"bsram{i}.hex missing (run first)")
            continue
        mem = _load_hex(p)
        # M51 fix: silent-drop of z/x entries HIDES floating data lanes (the
        # first CH2 capture looked "empty" while 256 words were actually
        # written with Z-laden bits). Count and report them explicitly.
        n_zx = sum(1 for v in mem if v is None)
        nz = [(a, v) for a, v in enumerate(mem) if v]
        print(f"\nBSRAM_{i}: {len(nz)} nonzero words / {len(mem)}"
              + (f"  [+{n_zx} words containing x/z — FLOATING LANES]" if n_zx else ""))
        if not nz:
            continue
        lo, hi = nz[0][0], nz[-1][0]
        print(f"  written range: [{lo}..{hi}]")
        print("  first 16 nonzero:",
              " ".join(f"{a}:{v:05x}" for a, v in nz[:16]))
        # ---- memory-geometry discovery ----
        # Hypothesis space: 18-bit word holds a DDR sample pair in two 8-bit
        # lanes at shifts (sA, sB); slots may be written in counter order or
        # bit-reversed order (the raw ADA assembly looks reversed). Score each
        # combo by ramp continuity: fraction of consecutive extracted samples
        # where next == cur+1 (mod 256).
        addrs = [a for a, _ in nz]
        words = {a: v for a, v in nz}
        stride = min(b - a for a, b in zip(addrs, addrs[1:])) or 1
        slots = sorted(addrs)
        nbits = max(1, (max(slots) // stride)).bit_length()

        def revbits(x, n):
            r = 0
            for _ in range(n):
                r = (r << 1) | (x & 1)
                x >>= 1
            return r

        orders = {
            "addr-asc": slots,
            f"bitrev{nbits}": sorted(slots,
                                     key=lambda a: revbits(a // stride, nbits)),
        }
        results = []
        for oname, ordslots in orders.items():
            for sA in range(0, 11):
                for sB in range(0, 11):
                    if sA == sB:
                        continue
                    seq = []
                    for a in ordslots:
                        v = words[a]
                        seq += [(v >> sA) & 0xFF, (v >> sB) & 0xFF]
                    good = sum(1 for x, y in zip(seq, seq[1:])
                               if y == (x + 1) % 256)
                    results.append((good / (len(seq) - 1), oname, sA, sB))
        results.sort(reverse=True)
        print(f"  write stride: {stride}; geometry scores (ramp continuity):")
        for score, oname, sA, sB in results[:3]:
            print(f"    {100*score:5.1f}%  order={oname:<10} "
                  f"laneA=word[{sA+7}:{sA}] laneB=word[{sB+7}:{sB}]")

if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else "build"
    if cmd == "wave":
        gen_wave(sys.argv[2] if len(sys.argv) > 2 else "ramp")
    elif cmd == "build":
        sys.exit(gen())
    elif cmd == "run":
        run(sys.argv[2] if len(sys.argv) > 2 else "")
    elif cmd == "check":
        check()
    else:
        sys.exit(f"unknown command: {cmd}")
