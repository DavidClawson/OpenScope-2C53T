// ============================================================================
// s2_core_top.v — S2 integration top: the functional command/window stack as
//                 ONE design, sized and synthesized end-to-end (docs/09 S2).
//
//   SPI pads -> spi_protocol (CSN framing, byte assembly)
//            -> spi_cmd_router (exchange events)
//            -> window_model ([F]/[H]/[A]-tagged behavioral window)
//
// WHY spi_receiver IS NOT INSTANTIATED HERE (deliberate, recorded):
//   The faithful M28 receiver and the functional protocol stack are two
//   parallel RX paths until the LW-layer question resolves (policy_spi roots,
//   M28 §4 / M29 CSN hypothesis). Wiring the receiver into this top with no
//   consumer would have yosys strip it as dead logic; giving it fake consumers
//   would enshrine an unproven merge. It stays a standalone verified artifact
//   (own acceptance test + own synthesis-smoke flow) until the integration
//   decision has evidence behind it. When that day comes, the merge point is
//   here: replace u_proto's sampling internals or gate one path off.
//
// CLOCKING (smoke-honest):
//   - sclk: SPI clock domain — protocol + router.
//   - wclk: window reference tick — window_model only. On the real board this
//     is an osc-domain or PLL-channel clock (stock keeps window state in BOTH
//     domains with a CDC handshake, M34 §1-2; window_model [A2] documents the
//     single-domain abstraction). This top exposes both clocks as pins so the
//     final placement can pick real sources; do NOT assume they are related.
//   - Cross-domain event path (wr_strobe pulse sclk->wclk) relies on
//     window_model [A4] episode edge-detection; a production build should
//     insert a proper handshake stage here (tracked, not hidden).
//
// OBSERVABILITY PORTS are deliberately minimal (pin-budget discipline for
// future real builds): window state quad + fill counter low byte + last seen
// write address. Everything else lives in sim hierarchies.
// ============================================================================
`default_nettype none
module s2_core_top #(
    parameter [7:0]  ARM_ADDR    = 8'h01,   // [H] slot — see window_model
    parameter [7:0]  ARM_VAL     = 8'h08,
    parameter [10:0] FILL_WORDS  = 11'd256  // [F-M7]
) (
    input  wire       sclk,          // SPI clock (pad side: SCLK, pins 16 net)
    input  wire       si,            // MOSI  (pad side: SI,  pins 24 net)
    input  wire       csn,           // CS_N  (pad side:      pins 23 net)
    input  wire       lw,            // stock LB21 carrier hypothesis input
                                     //        (tie 0 = trace conditions, M29)
    input  wire       wclk,          // window reference tick (see header)
    input  wire       wrst,          // sync reset for window (GSR-equivalent)
    // ----- window state observability ---------------------------------------
    output wire       w_run,
    output wire       w_done,
    output wire       w_gate,        // run & ~done ([F] 0x3300-shaped gate)
    output wire       w_halted,
    output wire [7:0] fill_low,      // fill_count[7:0]
    output wire [7:0] wr_addr_obs    // last committed len==2 exchange address
);

    // ---- protocol layer ------------------------------------------------------
    wire [7:0] rx_byte;
    wire       rx_valid;
    wire [7:0] frame_cmd_unused;
    wire [3:0] bitcnt_unused;
    wire       framed;

    spi_protocol u_proto (
        .sclk(sclk), .csn(csn), .si(si),
        .rx_byte(rx_byte), .rx_valid(rx_valid),
        .frame_cmd(frame_cmd_unused), .bitcnt(bitcnt_unused),
        .framed(framed)
    );

    // ---- exchange router ------------------------------------------------------
    wire       ex_commit_unused;
    wire [3:0] ex_len_unused;
    wire       ex_long_unused;
    wire [7:0] ex_b0_unused, ex_b1_unused;
    wire       wr_strobe, cmd_single_unused;
    wire [7:0] wr_addr, wr_val, cmd_byte_unused;

    spi_cmd_router u_router (
        .sclk(sclk), .rx_byte(rx_byte), .rx_valid(rx_valid), .framed(framed),
        .ex_commit(ex_commit_unused), .ex_len(ex_len_unused),
        .ex_long(ex_long_unused), .ex_b0(ex_b0_unused), .ex_b1(ex_b1_unused),
        .wr_strobe(wr_strobe), .wr_addr(wr_addr), .wr_val(wr_val),
        .cmd_single(cmd_single_unused), .cmd_byte(cmd_byte_unused)
    );

    // ---- behavioral window -----------------------------------------------------
    wire [10:0] fill_count;

    window_model #(
        .ARM_ADDR(ARM_ADDR), .ARM_VAL(ARM_VAL), .FILL_WORDS(FILL_WORDS)
    ) u_window (
        .clk(wclk), .rst(wrst),
        .wr_strobe(wr_strobe), .wr_addr(wr_addr), .wr_val(wr_val),
        .run(w_run), .done(w_done), .gate(w_gate), .filling(),
        .fill_count(fill_count), .halted(w_halted)
    );

    assign fill_low   = fill_count[7:0];
    assign wr_addr_obs = wr_addr;    // router holds it after each commit

endmodule
`default_nettype wire
