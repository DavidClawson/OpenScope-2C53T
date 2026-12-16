// ============================================================================
// adc_front.v — S3 capture-path front end: DDR pad sampling -> 18-bit word
//               assembly -> clean word counter.  Functional clean-room build
//               from decoded stock behavior; epistemic tags per house rules:
//                 [F] verified fact (milestone cited)
//                 [H] hypothesis / open semantics
//                 [A] modeling choice (free architecture, documented)
//
// Verified stock facts encoded here
// ---------------------------------
// [F-M7/M52] An 18-bit BSRAM word = one DDR sample PAIR of one ADC bus:
//            lower group = edge-A samples, upper group = edge-B samples.
// [F-M52]    CH1 truth table: live bits {0..7} U {9..16}; bit 8 and bit 17
//            are READBACK-SHARED const-0 holes (macro wire-sharing, M52 §2).
//            CH2 truth table: live {0..6} U {9..15}; bits 7,16 FLOATING in
//            stock (unbonded 8th-pad slots), 8,17 same shared-zero holes.
// [F-M53a]   Edge-B placement: CH1 pad p -> bit p+8 (pad 0's copy lands on
//            the bit-8 hole => LOST, walk run "(0)" had no partner);
//            CH2 pad p -> bit p+9 (all seven copies survive).
//            Unified rule implemented below: B_DEST = p + BASE_B, drops if
//            dest == 8 (hole) or dest > 16 (out of word).
// [F-M52]    CH2 word[15:9] decodes 256/256 (100%) vs the regenerated
//            right-ramp at word granularity, strict +1 per written slot in
//            address order — acceptance reference for this module's output.
// [F-M51]    Capture enable is a LEVEL: run & ~inhibit (shared run flop
//            R13C4_Q2; CH1 inhibit R13C3_Q2, CH2 inhibit R6C17_Q0). Per
//            M48 law: consumers edge-detect episodes; this module passes
//            levels through untouched.
// [F-M50b]   Writes HALT at capacity (256 words/run) — enforced by the
//            WINDOW layer (window_model.v), deliberately NOT here: this
//            front end keeps pacing words while enabled; the consumer stops
//            counting. Separation mirrors the stock split (CEA gate vs BSRAM).
// [F-M7]     Raw stock write-address encoding is stride-16-with-jumps in
//            fused ADA space (both channels, M53a corrected tables) — a
//            routing artifact of the physical pin map. [A] This module uses
//            a CLEAN linear word counter instead; stream identity (what the
//            golden vectors compare) is address-order-preserving either way.
// [H-M53a]   CH1 bit 16: lit under all-pads-hot stimulus, never by any
//            one-hot pad walk. Tied 0 here; do not "fix" without evidence.
// [H-M7]     Lane bit0 semantics: superseded by M52 truth tables (bit0 =
//            plain pad data, proven by const-stimulus runs). Kept as a tag
//            only because old docs still say "open".
//
// Sampling semantics [F-cells_sim/m_capture IDDRC model, trace-verified]:
//   Q0(T) = D(T)          (posedge sample)
//   Q1(T) = D(T - half)   (negedge-sampled D, republished at next posedge)
// The behavioral wrapper adc_ddr_sampler below mirrors EXACTLY that model
// (simulation aid). For synthesis, replace it with vendor IDDRC instances —
// the core beyond it is portable synchronous logic.
// ============================================================================

// ---------------------------------------------------------------------------
// Behavioral DDR input sampler (SIM ONLY — mirrors yosys-gowin cells_sim
// absence + m_capture prims model semantics; not for synthesis)
// ---------------------------------------------------------------------------
module adc_ddr_sampler #(parameter PADS = 8) (
    input  wire             clk,
    input  wire [PADS-1:0]  d,
    output wire [PADS-1:0]  q0,
    output wire [PADS-1:0]  q1
);
    // synopsys translate_off
    reg [PADS-1:0] f;
    reg [PADS-1:0] q0_r, q1_r;
    initial begin q0_r = {PADS{1'b0}}; q1_r = {PADS{1'b0}}; f = {PADS{1'b0}}; end
    always @(negedge clk) f <= d;                       // fall-edge sample
    always @(posedge clk) begin q0_r <= d; q1_r <= f; end // Q0=D, Q1=prev-f
    assign q0 = q0_r;
    assign q1 = q1_r;
    // synopsys translate_on
endmodule

// ---------------------------------------------------------------------------
// Portable core: assembly + pacing + clean counter
// ---------------------------------------------------------------------------
module adc_front #(
    parameter PADS   = 8,   // 8 = CH1/left bus [F-M50], 7 = CH2/right bus
    parameter BASE_B = 8    // edge-B bit base: CH1=8 [F-M53a], CH2=9
) (
    input  wire             cap_clk,   // GB20-domain capture clock [F-M50]
    input  wire [PADS-1:0]  q0,        // edge-A samples (IDDRC Q0 vector)
    input  wire [PADS-1:0]  q1,        // edge-B samples (IDDRC Q1 vector)
    input  wire             run,       // LEVEL [F-M51/M48]
    input  wire             inhibit,   // LEVEL (done/busy flop Q) [F-M51]
    output reg  [17:0]      wdata,     // assembled 18-bit word (holes tied 0)
    output reg              wvalid,    // LEVEL: wdata refreshed this cycle
    output reg  [7:0]       waddr      // clean linear word counter [A-M7]
);
    // [F-M51] capture-enable LEVEL passthrough (no pulse-shaping here; the
    // M48 law lives in consumers)
    wire en = run & ~inhibit;
    integer p;                        // Verilog-2005: no block-local decls

    always @(posedge cap_clk) begin
        if (en) begin
            // ---- word assembly ------------------------------------------------
            // Default: every bit 0 = the hole policy ([F-M52]: bits 8/17 are
            // shared-zero in stock; floating 7/16 (CH2) and mystery 16 (CH1)
            // are tied 0 here as documented [A]).
            wdata <= 18'd0;
            for (p = 0; p < PADS; p = p + 1) begin
                // edge-A group: pad p -> bit p  ([F-M52] live lower group)
                wdata[p] <= q0[p];
                // edge-B group: pad p -> bit p+BASE_B, dropped when the
                // destination hits the bit-8 hole or leaves the word [F-M53a]
                if ((p + BASE_B) != 8 && (p + BASE_B) <= 16)
                    wdata[p + BASE_B] <= q1[p];
            end
            wvalid <= 1'b1;
            waddr  <= waddr + 8'd1;      // clean linear counter [A-M7]
        end else begin
            wvalid <= 1'b0;              // parked-bus law: levels idle low
        end
    end
endmodule

// ---------------------------------------------------------------------------
// Convenience wrappers pinning the two verified channel configurations
// ---------------------------------------------------------------------------
module adc_front_ch1 (
    input  wire        cap_clk,
    input  wire [7:0]  din,        // left-bus pads D7..D0 order per pad wiring
    input  wire        run,
    input  wire        inhibit,
    output wire [17:0] wdata,
    output wire        wvalid,
    output wire [7:0]  waddr
);
    wire [7:0] q0, q1;
    adc_ddr_sampler #(.PADS(8)) samp (.clk(cap_clk), .d(din), .q0(q0), .q1(q1));
    adc_front #(.PADS(8), .BASE_B(8)) core (
        .cap_clk(cap_clk), .q0(q0), .q1(q1),
        .run(run), .inhibit(inhibit),
        .wdata(wdata), .wvalid(wvalid), .waddr(waddr));
endmodule

module adc_front_ch2 (
    input  wire         cap_clk,
    input  wire [6:0]   din,       // right-bus pads (7 — no 8th position [F])
    input  wire         run,
    input  wire         inhibit,
    output wire [17:0]  wdata,
    output wire         wvalid,
    output wire [7:0]   waddr
);
    wire [6:0] q0, q1;
    adc_ddr_sampler #(.PADS(7)) samp (.clk(cap_clk), .d(din), .q0(q0), .q1(q1));
    adc_front #(.PADS(7), .BASE_B(9)) core (
        .cap_clk(cap_clk), .q0(q0), .q1(q1),
        .run(run), .inhibit(inhibit),
        .wdata(wdata), .wvalid(wvalid), .waddr(waddr));
endmodule