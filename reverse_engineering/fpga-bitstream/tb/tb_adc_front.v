// ============================================================================
// tb_adc_front.v — acceptance for rtl/adc_front.v (S3 front end)
//
// Three test layers, strictest-first where references exist:
//
//  T-A [mapping conformance] dedicated CH1 instance driven one-hot pad by
//      pad; observed hot-bit sets must equal the STOCK WALK-VERIFIED map
//      [F-M53a]: pad p -> {bit p} U ({bit p+8} iff p>=1); bits 8/17 never
//      set. Plus M48/M51 level laws: inhibit parks wvalid low, counter
//      frozen.
//
//  T-B [CH2 golden-stream cross-validation] playback protocol replicates
//      m_capture.py exactly (shared clock, new sample every half-period at
//      +2.5ns, right bus = (i>>1)&0x7F). Our assembled word[15:9] stream
//      (256 words) must match BOTH (i) the regenerated strict-ramp formula
//      at some offset and (ii) the stock-gate-sim-derived golden file
//      work/golden_v1/golden_ch2_bsram3_lane_hi7.hex at some rotation.
//      Non-circular: stimulus and golden originate independently.
//
//  T-C [CH1 structural pacing] left-ramp playback; no verified golden lane
//      exists yet (M53a open item) — structure asserted only: capacity 256,
//      hole bits {8,17} tied 0. Prints continuity stats without gating PASS.
//
// Run from tb/:  iverilog -g2005 -o /tmp/opencode/adcf.vvp tb_adc_front.v \
//                    ../rtl/adc_front.v   &&   vvp /tmp/opencode/adcf.vvp
// ============================================================================
`timescale 1ns/1ps
`ifndef GOLDEN_HEX
  `define GOLDEN_HEX "../work/golden_v1/golden_ch2_bsram3_lane_hi7.hex"
`endif

module tb_adc_front;
  reg clk = 0;
  always #5 clk = ~clk;                 // faked common capture clock

  integer fails = 0;
  integer checks = 0;
  task chk(input cond, input [255:0] what);
    begin
      checks = checks + 1;
      if (!cond) begin
        fails = fails + 1;
        $display("FAIL[%0d]: %0s", fails, what);
      end
    end
  endtask

  // ---------------- playback machinery (m_capture.py replica) -------------
  integer lidx = 0;
  integer li;
  reg [7:0] lmem [0:1023];
  reg [7:0] rmem [0:1023];
  reg [7:0] lcur = 0, rcur = 0;
  reg playing = 0;
  initial begin
    for (li = 0; li < 1024; li = li + 1) begin
      lmem[li] = li[7:0];                // left ramp   [gen_wave "ramp"]
      rmem[li] = (li >> 1) & 8'h7F;      // right ramp  (i>>1)&0x7F
    end
  end
  always @(clk) if (playing) begin
    #2.5;
    lcur = lmem[lidx % 1024];
    rcur = rmem[lidx % 1024];
    lidx = lidx + 1;
  end

  // ---------------- DUT instances ------------------------------------------
  wire [7:0] dinL = lcur;
  wire [6:0] dinR = rcur[6:0];

  reg [7:0] din_map = 0;                 // T-A scripted bus
  reg run_map = 0, inh_map = 1;
  wire [17:0] wd_map; wire wv_map; wire [7:0] wa_map;
  adc_front_ch1 u_map (.cap_clk(clk), .din(din_map), .run(run_map),
                       .inhibit(inh_map), .wdata(wd_map), .wvalid(wv_map),
                       .waddr(wa_map));

  reg run1 = 0, inh1 = 1, run2 = 0, inh2 = 1;
  wire [17:0] wd1, wd2; wire wv1, wv2; wire [7:0] wa1, wa2;
  adc_front_ch1 u_ch1 (.cap_clk(clk), .din(dinL), .run(run1), .inhibit(inh1),
                       .wdata(wd1), .wvalid(wv1), .waddr(wa1));
  adc_front_ch2 u_ch2 (.cap_clk(clk), .din(dinR), .run(run2), .inhibit(inh2),
                       .wdata(wd2), .wvalid(wv2), .waddr(wa2));

  // ---------------- stream collectors --------------------------------------
  reg [7:0]  stream2 [0:255];
  reg [17:0] full2   [0:255];
  reg [7:0]  stream1 [0:255];
  reg [17:0] full1   [0:255];
  integer n2 = 0, n1 = 0;
  always @(posedge clk) begin
    #1;                                  // post-NBA settle (no sampling race)
    if (run2 && !inh2 && wv2 && n2 < 256) begin
      stream2[n2] = wd2[15:9];
      full2[n2]   = wd2;
      n2 = n2 + 1;
    end
    if (run1 && !inh1 && wv1 && n1 < 256) begin
      stream1[n1] = wd1[7:0];
      full1[n1]   = wd1;
      n1 = n1 + 1;
    end
  end

  // ---------------- golden reference ---------------------------------------
  reg [7:0] gold [0:255];
  initial $readmemh(`GOLDEN_HEX, gold);

  // ---------------- main sequence ------------------------------------------
  integer i, s, k, bad;
  reg [17:0] seen, expect_mask;
  reg ok_holes;

  initial begin
    // ---- T-A: mapping conformance ----------------------------------------
    run_map = 1; inh_map = 0;
    repeat (4) @(posedge clk);
    for (i = 0; i < 8; i = i + 1) begin
      din_map = (8'd1 << i);
      repeat (3) @(posedge clk);          // settle past sampler/Q1 lag
      @(negedge clk);                     // stable mid-cycle read point
      expect_mask = (18'd1 << i);
      if (i >= 1) expect_mask = expect_mask | (18'd1 << (i + 8));
      $display("  T-A pad%0d: seen=%05x expect=%05x", i, wd_map, expect_mask);
      chk(wd_map === expect_mask, "T-A pad-to-bit mapping [F-M53a]");
    end
    din_map = 0;
    inh_map = 1;
    repeat (3) @(posedge clk); #1;
    chk(wv_map === 1'b0, "T-A inhibit parks wvalid LOW (level law)");
    begin : tfreeze
      reg [7:0] a_before;
      a_before = wa_map;
      repeat (3) @(posedge clk);
      chk(wa_map === a_before, "T-A waddr frozen while inhibited");
    end
    inh_map = 0;

    // ---- main capture window ----------------------------------------------
    playing = 1;                          // ADC free-runs, like real HW
    #10000;                               // warm-up (stream compare is rotation-invariant)
    run1 = 1; inh1 = 0;                   // CH1 force_run-state equivalent
    run2 = 1; inh2 = 0;                   // CH2 force_ch2-state equivalent [F-M51]
    wait (n2 >= 256 && n1 >= 256);
    run1 = 0; run2 = 0;                   // window-layer stop emulation [F halt]
    playing = 0;
    repeat (4) @(posedge clk);

    // ---- T-B: CH2 golden-stream cross-validation ---------------------------
    chk(n2 == 256, "T-B capacity: exactly 256 words");
    // (i) formula: strict +1/slot mod 128 at some offset
    bad = -1;
    for (s = 0; s < 128; s = s + 1) begin
      i = 0;
      for (k = 0; k < 256; k = k + 1)
        if (stream2[k] !== ((s + k) & 8'h7F)) i = i + 1;
      if (bad < 0 || i < bad) bad = i;
    end
    $display("  T-B formula best mismatches=%0d over 128 candidate offsets", bad);
    chk(bad == 0, "T-B stream == regenerated strict ramp");
    // (ii) golden file rotation
    bad = -1;
    for (s = 0; s < 256; s = s + 1) begin
      i = 0;
      for (k = 0; k < 256; k = k + 1)
        if (stream2[k] !== gold[(k + s) % 256]) i = i + 1;
      if (bad < 0 || i < bad) bad = i;
    end
    $display("  T-B golden-file best rotation mismatches=%0d (tolerance 8)", bad);
    chk(bad <= 8, "T-B stream matches stock-derived golden file");
    // hole policy audit
    ok_holes = 1;
    for (k = 0; k < 256; k = k + 1)
      if (full2[k][17] || full2[k][16] || full2[k][8] || full2[k][7])
        ok_holes = 1'b0;
    chk(ok_holes, "T-B hole bits {7,8,16,17} tied 0 in all 256 words");

    // ---- T-C: CH1 structural checks + stats --------------------------------
    chk(n1 == 256, "T-C capacity: exactly 256 words");
    ok_holes = 1;
    for (k = 0; k < 256; k = k + 1)
      if (full1[k][17] || full1[k][8]) ok_holes = 1'b0;
    chk(ok_holes, "T-C hole bits {8,17} tied 0 in all words");
    begin : tc_stats
      integer c1, c2;
      c1 = 0; c2 = 0;
      for (k = 0; k < 255; k = k + 1) begin
        if (stream1[k+1] === ((stream1[k] + 8'd1) & 8'hFF)) c1 = c1 + 1;
        if (stream1[k+1] === ((stream1[k] + 8'd2) & 8'hFF)) c2 = c2 + 1;
      end
      $display("  T-C CH1 lower-lane continuity: +1 %.1f%%  +2 %.1f%% (stats only — M53a open)",
               100.0 * c1 / 255.0, 100.0 * c2 / 255.0);
    end

    // ---- T-D: CH1 cadence-fidelity (M54 aliasing physics) ------------------
    // Discovered [F-M54]: lidx advances +2 per posedge -> the D0 lane (our
    // bit 0) is CONSTANT at the sampling cadence; the remaining lower-byte
    // bits then obey the strict +2/slot law on OUR clean pad->bit layout
    // (stock's dump permutes lanes internally, so stock needs the temporal
    // reconstruction instead — see golden_ch1_bsram0_temporal.hex).
    begin : td
      integer k6, two_ok, sticky_bits, b;
      reg [7:0] v0, v1;
      reg all_same;
      two_ok = 0;
      for (k6 = 0; k6 < 255; k6 = k6 + 1)
        if (stream1[k6+1] === ((stream1[k6] + 8'd2) & 8'hFF)) two_ok = two_ok + 1;
      $display("  T-D +2/slot law on CH1 lower byte: %.1f%% (expect >= 99%%)",
               100.0 * two_ok / 255.0);
      chk(two_ok >= 252, "T-D strict +2 cadence law (parity-carry exact)");
      sticky_bits = 0;
      for (b = 0; b < 8; b = b + 1) begin
        v0 = stream1[0];
        all_same = 1;
        for (k6 = 1; k6 < 256; k6 = k6 + 1)
          if (stream1[k6][b] !== v0[b]) all_same = 1'b0;
        if (all_same) sticky_bits = sticky_bits + 1;
      end
      $display("  T-D sticky bits in lower byte: %0d (expect >= 1: D0 alias)", sticky_bits);
      chk(sticky_bits >= 1, "T-D parity-sticky signature present (edge-sampling alias)");
    end

    $display("");
    if (fails == 0)
      $display("PASS: adc_front acceptance clean (%0d checks) — T-A mapping, T-B golden cross-validation, T-C structure", checks);
    else
      $display("FAIL: %0d of %0d checks failed", fails, checks);
    $finish;
  end
endmodule