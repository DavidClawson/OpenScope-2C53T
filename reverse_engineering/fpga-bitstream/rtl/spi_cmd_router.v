// ============================================================================
// spi_cmd_router.v — S2 exchange packetizer: turns the spi_protocol byte/envelope
//                    stream into exchange-level events for semantic consumers.
//
// Contract from upstream (spi_protocol.v Note 2): rx_valid/rx_byte are a
// sticky-until-next-posedge (valid,payload) pair; `framed` is the ~CSN LEVEL
// (async pin). This module lives in the sclk domain and consumes exactly that:
//   - every posedge with rx_valid accumulates one byte — REGARDLESS of the
//     framed level at that instant. This is what makes the straddle case
//     safe: when CSN releases between the last bit's completing edge and the
//     next posedge, the final byte's (valid,payload) pair is observed at the
//     closing edge itself (verified in tb_pipeline T-P3);
//   - a framed->unframed transition commits the exchange once (one-shot);
//   - empty exchanges (zero bytes) commit nothing (silent; matches protocol
//     T5 semantics).
//
// Straddle arithmetic (the only tricky part): at the closing edge the
// accumulating byte may or may not already be counted. Effective values:
//   cnt_eff = cnt + rx_valid ; b0/b1 muxed from rx_byte when the relevant
//   slot is being filled THIS edge, else from registers.
//
// Classification views emitted (both, deliberately — see caveat):
//   ex_commit + ex_len(+ex_long) + ex_b0/ex_b1 : raw exchange view (ground
//     truth; 11-bit internal length so 1KB dummy-clock readout exchanges
//     cannot alias onto len==2);
//   wr_strobe(addr,val) when length==2 EXACTLY : the "arm-write" HEURISTIC.
//     Evidence: all five observed runtime writes are 2-byte CS blocks and
//     m_capture's spi_frame(a,v) drives every known-good exchange as a pair
//     [W1/W3]. CAVEAT (logged, not hidden): phase-7 handshake shows (05,00)
//     inside ONE CS block that the MCU intends as TWO single-byte commands
//     [W2 steps 30-35] — length alone cannot fully determine semantics.
//     Consumers needing certainty must use the raw view.
//   cmd_single(byte) when length==1 : single-command exchanges (handshake).
//
// Assumptions (documented): one bit per SCLK period (by construction);
// close-to-reopen gap >= 1 SCLK period (true on this board — us-scale
// software-NSS gaps [W1]; a sub-period reopen would smear the sticky final
// byte into the next exchange). Exchanges longer than 15 bytes: ex_len
// saturates at 15 with ex_long=1; strobes never fire (length tracked wide).
// ============================================================================
`default_nettype none
module spi_cmd_router (
    input  wire       sclk,
    input  wire [7:0] rx_byte,
    input  wire       rx_valid,
    input  wire       framed,        // ~CSN level from spi_protocol
    // ----- raw exchange view ------------------------------------------------
    output reg        ex_commit = 1'b0,   // 1-sclk pulse at exchange close
    output reg  [3:0]  ex_len,       // bytes committed (saturates at 15)
    output reg        ex_long,       // 1 when true length exceeded 15
    output reg  [7:0]  ex_b0,        // first byte (command/address position)
    output reg  [7:0]  ex_b1,        // second byte (0 when length<2)
    // ----- heuristic / convenience views -------------------------------------
    output reg        wr_strobe = 1'b0,   // length==2 heuristic: addr/val pair
    output reg  [7:0]  wr_addr,
    output reg  [7:0]  wr_val,
    output reg        cmd_single = 1'b0,  // length==1: single-byte command exch
    output reg  [7:0]  cmd_byte
);

    reg [10:0] cnt = 11'd0;          // wide: guards len==2 aliasing on big tx
    reg [7:0]  b0 = 8'h00, b1 = 8'h00;
    reg        framed_q = 1'b0;      // framed level sampled at previous posedge

    // ---- effective (this-edge-inclusive) view of the accumulated exchange --
    wire        closing = framed_q & ~framed;
    wire [10:0] cnt_eff = cnt + (rx_valid ? 11'd1 : 11'd0);
    wire        fill_b0 = (cnt == 11'd0) & rx_valid;   // first byte lands now
    wire        fill_b1 = (cnt == 11'd1) & rx_valid;   // second byte lands now
    wire [7:0]  eb0 = fill_b0 ? rx_byte : b0;
    wire [7:0]  eb1 = fill_b1 ? rx_byte : b1;

    always @(posedge sclk) begin
        ex_commit  <= 1'b0;          // pulses are 1-cycle
        wr_strobe  <= 1'b0;
        cmd_single <= 1'b0;

        if (rx_valid) begin          // accumulate FIRST (covers straddle)
            case (cnt)
                11'd0:  b0 <= rx_byte;
                11'd1:  b1 <= rx_byte;
                default: ;           // >2 bytes: first two kept for the views;
                                     // full-fidelity tap = raw byte stream
            endcase
            cnt <= cnt + 11'd1;
        end

        if (closing && (cnt_eff != 11'd0)) begin
            ex_commit <= 1'b1;
            ex_len    <= (cnt_eff > 11'd15) ? 4'd15 : cnt_eff[3:0];
            ex_long   <= (cnt_eff > 11'd15);
            ex_b0     <= eb0;
            ex_b1     <= (cnt_eff >= 11'd2) ? eb1 : 8'h00;
            if (cnt_eff == 11'd2) begin
                wr_strobe <= 1'b1;
                wr_addr   <= eb0;
                wr_val    <= eb1;
            end
            if (cnt_eff == 11'd1) begin
                cmd_single <= 1'b1;
                cmd_byte   <= eb0;
            end
            cnt <= 11'd0;            // fresh exchange (NBA ordering: this
            b0  <= 8'h00;            // assignment supersedes the accumulate
            b1  <= 8'h00;            // above when both fire on one edge)
        end

        framed_q <= framed;
    end

endmodule
`default_nettype wire
