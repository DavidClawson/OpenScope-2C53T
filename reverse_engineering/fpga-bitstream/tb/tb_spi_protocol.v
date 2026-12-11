// ============================================================================
// tb_spi_protocol.v — S2 protocol-layer acceptance test.
//
// Stimulus conventions from the stock harness itself (m_capture.py
// spi_frame/spi_byte: MSB-first, slave samples rising SCLK, CSN-framed) and
// the MCU-side spec (OpenScope FPGA_PROTOCOL_COMPLETE.md §3-4: mode 3 idle
// HIGH, software NSS, CS-high dummy-clock flush during handshake).
//
// Contract under test (see rtl/spi_protocol.v Note 2): level-based envelope
// (framed/bitcnt/frame_cmd) + edge-sampled byte stream (rx_valid/rx_byte,
// sticky until next posedge). Consumers observe at sclk edges; this TB does
// exactly that at negedges — no backdoor knowledge used.
//
// Checks:
//   T1  five stock arm-writes (01 08 / 02 03 / 06 00 / 07 00 / 08 AD)
//       -> exact 10-byte stream; frame_cmd==addr seen during each exchange;
//          every exchange closes clean (bitcnt snapshot == 0 at release)
//   T2  CS-high dummy clocks (handshake flush [W2]) -> framed stays low,
//       zero bytes emitted
//   T3  mid-byte abort -> partial snapshot !=0 at release, NO byte emitted
//       for the aborted exchange, following clean exchange recovers fully
//   T4  3-byte exchange (cmd + 2 data) -> 3 bytes streamed
//   T5  empty exchange (CSN pulse, zero clocks) -> silent
//   T6  back-to-back exchanges at minimum gap -> no cross-exchange bleed
// ============================================================================
`timescale 1ns / 1ps
`default_nettype none
module tb_spi_protocol;

    reg sclk = 1;          // SPI mode 3 idles HIGH
    reg csn  = 1;
    reg si   = 0;

    wire [7:0] rx_byte;
    wire       rx_valid;
    wire [7:0] frame_cmd;
    wire [3:0] bitcnt;
    wire       framed;

    spi_protocol dut (.sclk(sclk), .csn(csn), .si(si),
                      .rx_byte(rx_byte), .rx_valid(rx_valid),
                      .frame_cmd(frame_cmd), .bitcnt(bitcnt), .framed(framed));

    // ---- observation at negedge sclk (outputs settled from prior posedge) --
    integer nb = 0;
    reg [7:0] stream [0:63];
    integer n_bytes_t2 = 0;             // bytes seen while T2 armed
    integer framed_low_violations = 0;  // framed high during T2 window
    reg t2_guard = 0;
    integer n_exch_clean = 0, n_exch_partial = 0;
    reg [7:0] cmd_seen [0:15];          // frame_cmd sampled at each clean close
    integer n_cmd_seen = 0;
    reg [3:0] snap_bits;                // bitcnt snapshot taken pre-release
    integer exh_open = 0;

    always @(negedge sclk) begin
        if (rx_valid && nb < 64) begin stream[nb] = rx_byte; nb = nb + 1; end
        if (t2_guard) begin
            if (rx_valid) n_bytes_t2 = n_bytes_t2 + 1;
            if (framed)   framed_low_violations = framed_low_violations + 1;
        end
        if (framed) exh_open = 1;
    end

    // ---- drivers ------------------------------------------------------------
    task send_bit(input b);
        begin si = b; #1 sclk = 1'b0; #1 sclk = 1'b1; #1; end
    endtask

    task send_byte(input [7:0] v);
        integer i;
        begin for (i = 7; i >= 0; i = i - 1) send_bit(v[i]); end
    endtask

    task send_bits(input integer n);     // n arbitrary bits (seed 0xA5 pattern)
        integer i;
        begin for (i = n-1; i >= 0; i = i - 1) send_bit((8'hA5 >> i) & 1); end
    endtask

    task exchange_open;  begin snap_bits = 0; csn = 0; exh_open = 1; #2; end endtask
    task exchange_close;                            // all sampling BEFORE release
        begin
            snap_bits = bitcnt;
            if (snap_bits == 0) n_exch_clean = n_exch_clean + 1;
            else                n_exch_partial = n_exch_partial + 1;
            if (snap_bits == 0 && n_cmd_seen < 16) begin
                cmd_seen[n_cmd_seen] = frame_cmd; n_cmd_seen = n_cmd_seen + 1;
            end
            #2; csn = 1;
            // retire tick: the final byte's (valid,payload) pair is sticky
            // until the next posedge; with the bus parked HIGH no negedge
            // follows, so emit one observe-then-retire pulse (csn high keeps
            // the DUT's counter state cleared; the pulse only lets edge
            // consumers collect the last pair, then retires the valid).
            #2; sclk = 0; #1; sclk = 1; #1;
            exh_open = 0; #4;
        end
    endtask

    task arm_write(input [7:0] a, input [7:0] v);
        begin exchange_open; send_byte(a); send_byte(v); exchange_close; end
    endtask

    integer fails = 0;
    task chk(input integer got, input integer want, input [255:0] what);
        begin
            if (got !== want) begin
                fails = fails + 1;
                $display("FAIL %0s: got %0d want %0d", what, got, want);
            end
        end
    endtask
    task chk8(input [7:0] got, input [7:0] want, input [255:0] what);
        begin
            if (got !== want) begin
                fails = fails + 1;
                $display("FAIL %0s: got %h want %h", what, got, want);
            end
        end
    endtask

    initial begin
        // Time-zero settling: declaration initializers (csn=1 etc.) and this
        // block both execute at t=0 in unspecified order — driving csn=0
        // before the initializers land corrupts ONLY the first exchange
        // (falsified in sim M47: first exchange garbled, all others exact).
        #1;
        // ---------------- T1: the five stock arm-writes ----------------
        arm_write(8'h01, 8'h08);
        arm_write(8'h02, 8'h03);
        arm_write(8'h06, 8'h00);
        arm_write(8'h07, 8'h00);
        arm_write(8'h08, 8'hAD);
        #10;
        chk(nb, 10, "T1 bytes");
        if (nb == 10) begin
            if (stream[0]!==8'h01||stream[1]!==8'h08||stream[2]!==8'h02||
                stream[3]!==8'h03||stream[4]!==8'h06||stream[5]!==8'h00||
                stream[6]!==8'h07||stream[7]!==8'h00||stream[8]!==8'h08||
                stream[9]!==8'hAD) begin
                fails = fails + 1; $display("FAIL T1 stream content");
            end
        end
        chk(n_exch_clean, 5, "T1 clean closes");
        chk(n_exch_partial, 0, "T1 no partials");
        if (n_cmd_seen >= 5) begin
            if (cmd_seen[0]!==8'h01||cmd_seen[1]!==8'h02||cmd_seen[2]!==8'h06||
                cmd_seen[3]!==8'h07||cmd_seen[4]!==8'h08) begin
                fails = fails + 1; $display("FAIL T1 frame_cmd seq");
            end
        end else begin fails = fails + 1; $display("FAIL T1 cmd snapshots"); end

        // -------- T2: CS-high dummy clocks (handshake flush) --------------
        t2_guard = 1;
        repeat (2) send_byte(8'h00);        // sclk runs, csn stays 1
        #6;
        t2_guard = 0;
        chk(framed_low_violations, 0, "T2 framed stayed low");
        chk(n_bytes_t2, 0, "T2 no bytes");
        chk(nb, 10, "T2 stream unchanged");

        // -------- T3: mid-byte abort + recovery ----------------------------
        exchange_open; send_bits(5); exchange_close;   // 5 bits, released
        #6;
        chk(n_exch_partial, 1, "T3 partial snap");
        chk(nb, 10, "T3 partial byte dropped");
        arm_write(8'h01, 8'h08);                        // recovery exchange
        #6;
        chk(n_exch_clean, 6, "T3 recovery clean");
        chk(nb, 12, "T3 recovery bytes");
        if (stream[10]!==8'h01||stream[11]!==8'h08) begin
            fails = fails + 1; $display("FAIL T3 recovery content");
        end

        // -------- T4: 3-byte exchange ---------------------------------------
        exchange_open; send_byte(8'h12); send_byte(8'hAA); send_byte(8'h55);
        exchange_close;
        #6;
        chk(nb, 15, "T4 bytes");
        chk(n_exch_clean, 7, "T4 clean closes");
        if (stream[12]!==8'h12||stream[13]!==8'hAA||stream[14]!==8'h55) begin
            fails = fails + 1; $display("FAIL T4 content");
        end

        // -------- T5: empty exchange (silent) --------------------------------
        exchange_open; exchange_close;
        #6;
        chk(n_exch_clean, 8, "T5 counted clean-but-empty");  // snap==0 by defs
        chk(nb, 15, "T5 no bytes");
        chk8(frame_cmd, 8'h00, "T5 cmd latch cleared after close");

        // -------- T6: back-to-back exchanges, minimum gap ---------------------
        arm_write(8'hAB, 8'hCD);
        arm_write(8'hEF, 8'h01);
        #6;
        chk(nb, 19, "T6 bytes");
        chk(n_exch_clean, 10, "T6 clean closes");
        if (stream[15]!==8'hAB||stream[16]!==8'hCD||
            stream[17]!==8'hEF||stream[18]!==8'h01) begin
            fails = fails + 1; $display("FAIL T6 content");
        end

        if (fails == 0)
            $display("PASS: spi_protocol framing/bytes/envelope all clean (T1-T6)");
        else
            $display("FAIL: %0d checks failed", fails);
        $finish;
    end

endmodule
`default_nettype wire
