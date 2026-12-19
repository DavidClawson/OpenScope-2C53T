// ============================================================================
// window_model.v — S2 behavioral model of the stock capture-window controller.
//
// PURPOSE: make the arm-writes DO something in sim (doc 09 S2 clause: "arm
// sequence reproduces M34 window behavior in sim") while keeping every
// epistemic status explicit. Each block below is tagged:
//   [F]  FACT — verified from netlist/capture analysis (milestone cited)
//   [H]  HYPOTHESIS — working assumption, swappable parameter
//   [A]  ASSUMPTION — modeling choice where evidence is absent
//
// EPISTEMIC INVENTORY (what this module deliberately does NOT know):
//   - Which register addresses mean what. The five observed runtime writes
//     (01 08 / 02 03 / 06 00 / 07 00 / 08 AD) have NEVER been semantically
//     decoded on either side (bitstream cones or MCU firmware). Only their
//     existence + wire shape are fact. [H slots below]
//   - The exact re-arm condition. m_rearm.py's open question (does re-arm ride
//     IOR1B alone or gate on an SPI-register bit?) is still open; bench
//     observation says toggling the candidate run pin alone did NOT re-arm.
//     [A1 models re-arm as "fresh matching arm-write"]
//   - Stock keeps window state in TWO clock domains (PLL fast-write side +
//     osc slow-read side, CDC handshake — M34 §1/§2). This model is a single
//     abstracted tick domain. [A2] Integration must place a real CDC stage
//     if timing faithfulness matters.
// ============================================================================
`default_nettype none
module window_model #(
    // [H] which write arms the window (M7 named these "arm writes"; the
    //     addr->val reading is the working interpretation, W3-tagged)
    parameter [7:0] ARM_ADDR       = 8'h01,
    parameter [7:0] ARM_VAL        = 8'h08,
    // [F-M7] BSRAM_0 capacity: 256 words = 512 samples per channel run
    //        (read size cross-checked vs 2026-06-12 Saleae capture)
    parameter [10:0] FILL_WORDS    = 11'd256,
    // [A3] reset polarity: sync, active high, GSR-equivalent
    parameter        RST_POLARITY  = 1'b1
) (
    input  wire       clk,     // abstract reference tick [A2]
    input  wire       rst,
    // ----- command events from spi_cmd_router --------------------------------
    input  wire       wr_strobe,
    input  wire [7:0] wr_addr,
    input  wire [7:0] wr_val,
    // ----- window state -------------------------------------------------------
    output wire       run,     // window armed (latched)
    output wire       done,    // fill reached capacity (latched until re-arm)
    output wire       gate,    // [F-M7/M8] CEA-style gate = run & ~done
                               //   (stock R13C2_LUT4_3 INIT 0x3300)
    output wire       filling, // gate && clocking enabled this tick
    output reg  [10:0] fill_count,
    output wire       halted   // one-buffer-then-halt latched state
);

    // ---- run latch ------------------------------------------------------------
    // [H] set by matching arm-write pair. Clear: only by re-arm bookkeeping
    //     below ([A1]); stock's exact clear path is part of the open LW/CEB
    //     question (M34 §2: CEB roots sit on the unresolved LW layer).
    reg run_r = 1'b0;
    // [A4] ONE-SHOT arm detection: upstream strobes are "1 sclk period" pulses,
    //      but on a parked bus (no SCLK edges between exchanges — mode-3 idles
    //      HIGH and halts) they PERSIST as levels until the next edge arrives.
    //      M47-family idle physics. Sampling the level would re-fire the arm
    //      every clk tick (falsified in sim: fill counter pinned at 0), so we
    //      detect the rising EDGE of each assertion episode instead. A fresh
    //      exchange always produces a clean low-then-high episode (router
    //      clears strobes at its next posedge before any new commit).
    reg strobe_d = 1'b0;
    wire arm_hit = wr_strobe & ~strobe_d & (wr_addr == ARM_ADDR)
                                     & (wr_val == ARM_VAL);

    // ---- done latch + fill counter --------------------------------------------
    // [F-M7] capacity FILL_WORDS on the abstract tick; [F-M34/M7] after fill
    //   the engine HALTS (one-buffer-then-halt pathology) — no wrap, no
    //   auto-restart; done stays latched.
    reg done_r = 1'b0;

    always @(posedge clk) begin
        strobe_d <= wr_strobe;      // episode tracker (updated after arm_hit
                                     // reads the pre-edge level this cycle)
        if (rst == RST_POLARITY) begin
            run_r      <= 1'b0;
            done_r     <= 1'b0;
            fill_count <= 11'd0;
        end else begin
            if (arm_hit) begin
                // [A1] re-arm: fresh matching pair clears done and restarts
                //      the count. MODELED BEHAVIOR — pending m_rearm evidence.
                run_r      <= 1'b1;
                done_r     <= 1'b0;
                fill_count <= 11'd0;
            end else if (run_r && !done_r) begin
                fill_count <= fill_count + 11'd1;
                if (fill_count + 11'd1 >= FILL_WORDS)
                    done_r <= 1'b1;         // [F] halt at capacity
            end
            // run_r holds otherwise; non-matching writes are inert [H scope]
        end
    end

    assign run       = run_r;
    assign done      = done_r;
    assign gate      = run_r & ~done_r;     // [F-M7/M8] 0x3300-shaped gate
    assign filling   = gate;
    assign halted    = done_r;              // latched-stop observable

endmodule
`default_nettype wire
