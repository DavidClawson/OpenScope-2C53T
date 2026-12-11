// ============================================================================
// spi_protocol.v — S2 protocol layer: CSN framing + byte assembly + command
//                  demux scaffold for the 2C53T FPGA SPI interface.
//
// WIRE SPEC (sources, in precedence order):
//   [W1] tools/m_capture.py spi_frame()/spi_byte() — the STOCK netlist's own
//        acceptance harness drives frames exactly this way:
//          CSN=0; tsettle; byte(cmd); byte(val); tsettle; CSN=1
//        MSB first, one bit per SCLK period, slave-side sampling on the
//        active (rising) SCLK edge.
//   [W2] OpenScope FPGA_PROTOCOL_COMPLETE.md §3/§4 (MCU-side ground truth):
//        SPI mode 3 (CPOL=1 CPHA=1), 8-bit, MSB-first, software NSS;
//        exchanges = command byte then 0xFF-padded data bytes, full duplex;
//        handshake phase clocks DUMMY BYTES WITH CS HIGH (steps 28-29,
//        36-39) — those must be ignored wholesale.
//   [W3] Runtime traffic: five stock arm-writes observed on the bus
//        (01 08 / 02 03 / 06 00 / 07 00 / 08 AD — m_capture.py default
//        +writes list; M7-era Saleae captures). Working interpretation:
//        byte0 = register address, byte1 = value ("arm write"); the semantic
//        decoder (what each address does to the capture windows) is a later
//        increment gated on window-behavior parity (doc 09 S2 clause).
//
// ARCHITECTURE NOTE 1 (why this sits BESIDE spi_receiver, not on top):
//   The stock receiver cone provably has NO CSN input (M28: external input
//   to the whole 31-cell cone is SI alone), so stock byte-alignment cannot
//   originate inside that chain — it lives in the still-unresolved LW layer
//   (policy_spi roots R16C9_Q0/Q1/Q2, M28 §4). Rather than clone an
//   unobservable mechanism, this module implements the framing functionally.
//   spi_receiver.v remains the verified faithful physical-layer artifact;
//   merging the paths is deferred until the LW question resolves.
//
// ARCHITECTURE NOTE 2 (the physics that shaped this module):
//   A slave clocked ONLY by SCLK cannot observe a CS gap while the bus is
//   idle (zero clock edges => zero observations; SPI mode 3 idles SCLK HIGH
//   and the MCU halts it between exchanges). An earlier synchronizer-chain
//   design here was falsified in sim exactly that way: frame boundaries
//   smeared across exchanges and swallowed whole frames. The physically
//   correct primitive is therefore CSN-as-ASYNC-CLEAR on the bit counter /
//   shifter / command latch (standard SPI-slave technique; GW1N-2 FFs carry
//   async clear), with exchange segmentation exposed to the downstream
//   sclk-domain consumer as plain levels:
//       framed  — ~CSN, sampled by consumers at their own clock edges
//       bitcnt  — completed bits within the current byte (0..7)
//   A byte-completion valid (rx_valid) is REGISTERED SEPARATELY from the
//   async-cleared counter state so the final byte's valid survives CSN
//   release until the next SCLK edge (consumers sample at edges anyway).
//   Mid-byte CSN release discards the partial byte by construction (async
//   clear) — the consumer sees framed drop with bitcnt != 0 reachable via
//   observation cadence; exact abort bookkeeping is the consumer's.
//
// SCOPE LIMITS (recorded, not hidden):
//   - RX direction only; the FPGA->MCU response path (M34 Q-lane -> MUX2
//     cascade readout) is a later increment; no so_drive guesswork here.
//   - No semantic command decode yet: outputs are the raw byte stream +
//     framing envelope. The five-address table above is documented
//     knowledge, not yet baked into hardware.
//   - Assumes clean CS edges (software NSS; MCU settle times >> FF aperture
//     window). No debouncing — matches the bus's real discipline [W2].
// ============================================================================
`default_nettype none
module spi_protocol (
    input  wire       sclk,        // SPI clock (GB00 domain, posedge-active)
    input  wire       csn,         // chip select, active LOW (async clear source)
    input  wire       si,          // MOSI (MCU -> FPGA)
    // ----- byte stream ---------------------------------------------------
    output wire [7:0] rx_byte,     // last completed/current byte (see Note 2)
    output wire       rx_valid,    // 1-sclk-flag: a byte completed at the
                                   // most recent posedge; sticky until the
                                   // next posedge (survives end-of-exchange)
    // ----- framing envelope (levels for the sclk-domain consumer) ---------
    output wire [7:0] frame_cmd,   // first COMPLETED byte of current exchange;
                                   // async-cleared at CSN release
    output wire [3:0] bitcnt,      // completed bits in current byte (async
                                   // cleared at CSN release => 0 between tx)
    output wire       framed       // ~CSN level; consumers sample at edges
);

    // ---- bit counter + MSB-first shifter + first-byte latch ----------------
    // One writer per register; CSN release is the async clear (exchange end).
    // Register initializers = post-GSR safe state; Gowin packs as FF INIT.
    reg [3:0] bits   = 4'd0;
    reg [7:0] shifty = 8'h00;
    reg [7:0] cmd_r  = 8'h00;
    reg       cmd_l  = 1'b0;

    always @(posedge sclk or posedge csn) begin
        if (csn) begin
            // exchange end: drop partial byte, close command latch
            bits  <= 4'd0;
            shifty <= 8'h00;
            cmd_r <= 8'h00;
            cmd_l <= 1'b0;
        end else begin
            // framed traffic: every posedge carries one bit [W1].
            // CS-high activity never reaches here (csn high => async branch).
            shifty <= {shifty[6:0], si};
            if (bits == 4'd7) begin
                bits <= 4'd0;
                if (!cmd_l) begin
                    cmd_r <= {shifty[6:0], si};
                    cmd_l <= 1'b1;
                end
            end else begin
                bits <= bits + 4'd1;
            end
        end
    end

    // ---- byte publish: valid + payload, both outside the async clear ------
    // Set on the completing edge (pre-edge bits==7); cleared/overwritten at
    // the NEXT posedge. Deliberately NOT cleared by CSN release, so the
    // final byte's (valid, payload) pair survives exchange close and is
    // observed exactly once by any edge-sampling consumer.
    reg [7:0] byte_pub = 8'h00;
    reg       vld_r = 1'b0;
    always @(posedge sclk) begin
        vld_r <= (~csn) & (bits == 4'd7);
        if ((~csn) & (bits == 4'd7))
            byte_pub <= {shifty[6:0], si};
    end

    assign rx_byte   = byte_pub;
    assign rx_valid  = vld_r;
    assign frame_cmd = cmd_r;
    assign bitcnt    = bits;
    assign framed    = ~csn;

endmodule
`default_nettype wire
