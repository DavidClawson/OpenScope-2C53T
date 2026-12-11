// ============================================================================
// tb_pipeline.v — S2 end-to-end acceptance: pads -> spi_protocol ->
//                  spi_cmd_router -> window_model. The doc-09 S2 clause made
//                  concrete: "arm sequence reproduces M34 window behavior in
//                  sim" — at the mechanism level (run/gate/halt shape), with
//                  address semantics carried as the labeled [H] slots.
//
// Timing scheme:
//   - sclk driven by the SPI tasks (mode-3 discipline: idles HIGH);
//   - window clk free-runs at 2x the sclk rate, so every 1-sclk-period strobe
//     spans at least one wclk edge (capture guarantee without CDC guesswork;
//     real integration needs a proper stage — window_model [A2]);
//   - NOTE: with the bus parking HIGH after each last bit, EVERY exchange's
//     final byte arrives via the straddle path (sticky valid observed at the
//     close edge) — this TB exercises that arithmetic on every transaction
//     by construction.
//
// Cases:
//   T-P1 reset/idle: gate low, window inert
//   T-P2 inert writes (02 03 / 06 00 / 07 00 / 08 AD): no window effect
//   T-P3 arm write (01 08): router pair-strobe -> window run=1, gate=1
//   T-P4 fill+halt: FILL_WORDS ticks -> done=1, gate drops, count FREEZES at
//        capacity across further ticks (one-buffer-then-halt pathology)
//   T-P5 re-arm [A1]: fresh (01 08) clears done, refills, halts again
//   T-P6 handshake shapes: (05)(00) single-byte exchanges -> cmd_single view,
//        no window effect; (05,00) pair-shaped -> heuristic FIRES (documented
//        ambiguity) but window unaffected (addr mismatch)
//   T-P7 3-byte exchange: raw view len=3, no strobes, window inert
//   T-P8 empty exchange: silence everywhere
// ============================================================================
`timescale 1ns / 1ps
`default_nettype none
module tb_pipeline;

    // ---- SPI bus drivers -----------------------------------------------------
    reg sclk = 1;               // mode 3 idle HIGH
    reg csn  = 1;
    reg si   = 0;

    // ---- window reference tick (free-run 2x sclk rate; see header) ----------
    reg wclk = 0;
    always #1 wclk = ~wclk;     // 2ns period vs sclk 4ns
    reg wrst = 1;

    // ---- DUT chain -------------------------------------------------------------
    wire [7:0] rx_byte;  wire rx_valid;
    wire [7:0] frame_cmd; wire [3:0] bitcnt_p; wire framed;

    spi_protocol u_proto (.sclk(sclk), .csn(csn), .si(si),
                          .rx_byte(rx_byte), .rx_valid(rx_valid),
                          .frame_cmd(frame_cmd), .bitcnt(bitcnt_p),
                          .framed(framed));

    wire        ex_commit; wire [3:0] ex_len; wire ex_long;
    wire [7:0]  ex_b0, ex_b1;
    wire        wr_strobe, cmd_single;
    wire [7:0]  wr_addr, wr_val, cmd_byte;

    spi_cmd_router u_router (.sclk(sclk), .rx_byte(rx_byte),
                             .rx_valid(rx_valid), .framed(framed),
                             .ex_commit(ex_commit), .ex_len(ex_len),
                             .ex_long(ex_long), .ex_b0(ex_b0), .ex_b1(ex_b1),
                             .wr_strobe(wr_strobe), .wr_addr(wr_addr),
                             .wr_val(wr_val),
                             .cmd_single(cmd_single), .cmd_byte(cmd_byte));

    wire        w_run, w_done, w_gate, w_filling, w_halted;
    wire [10:0] w_fill;

    window_model #(.ARM_ADDR(8'h01), .ARM_VAL(8'h08), .FILL_WORDS(11'd256))
    u_window (.clk(wclk), .rst(wrst),
              .wr_strobe(wr_strobe), .wr_addr(wr_addr), .wr_val(wr_val),
              .run(w_run), .done(w_done), .gate(w_gate), .filling(w_filling),
              .fill_count(w_fill), .halted(w_halted));

    // ---- observation taps (router-level, sampled just before each commit -----
    //      completes its cycle; simplest: continuous monitors into arrays) ----
    integer n_pair = 0, n_single = 0, n_commit = 0;
    reg [7:0] pair_a [0:15], pair_v [0:15];
    integer n_ex3 = 0;
    integer np_before, nc_before;
    reg [7:0] last_b0, last_b1; reg [3:0] last_len;
    // Net-event sensing, NOT sclk-edge sampling: on a parked bus (idle HIGH,
    // zero SCLK edges between exchanges) strobe pulses PERSIST as levels until
    // the next edge — an edge-sampling observer misses them until the following
    // exchange (falsified in sim; M47-family idle physics). Values are held
    // stable through each episode, so reading at assert-time is safe.
    always @(posedge wr_strobe) begin
        if (n_pair < 16) begin
            pair_a[n_pair] = wr_addr; pair_v[n_pair] = wr_val;
            n_pair = n_pair + 1;
        end
    end
    always @(posedge cmd_single) n_single = n_single + 1;
    always @(posedge ex_commit) begin
        n_commit = n_commit + 1;
        last_b0 = ex_b0; last_b1 = ex_b1; last_len = ex_len;
        if (ex_len == 4'd3) n_ex3 = n_ex3 + 1;
    end

    // ---- SPI stimulus tasks (stock-harness conventions [W1]) ------------------
    task send_bit(input b);
        begin si = b; #1 sclk = 1'b0; #1 sclk = 1'b1; #1; end
    endtask
    task send_byte(input [7:0] v);
        integer i;
        begin for (i = 7; i >= 0; i = i - 1) send_bit(v[i]); end
    endtask
    task xfer_open;  begin csn = 0; #2; end endtask
    task xfer_close; begin #2; csn = 1; #2; sclk = 0; #1; sclk = 1; #1; #4; end endtask
    task exchange(input [7:0] a, input [7:0] v);
        begin xfer_open; send_byte(a); send_byte(v); xfer_close; end
    endtask
    task exchange1(input [7:0] a);
        begin xfer_open; send_byte(a); xfer_close; end
    endtask
    task exchange3(input [7:0] a, input [7:0] b, input [7:0] c);
        begin xfer_open; send_byte(a); send_byte(b); send_byte(c); xfer_close; end
    endtask

    // window ticks (each = one full wclk cycle; guarantees >=1 edge)
    task wticks(input integer n);
        integer i; begin for (i = 0; i < n; i = i + 1) @(posedge wclk); end endtask

    integer fails = 0;
    task chk(input integer got, input integer want, input [255:0] what);
        begin
            if (got !== want) begin
                fails = fails + 1;
                $display("FAIL %0s: got %0d want %0d", what, got, want);
            end
        end
    endtask

    initial begin
        #1;                       // t=0 settle (M47 trap)
        wrst = 1; wticks(4); wrst = 0; wticks(2);

        // ---- T-P1 reset/idle -------------------------------------------------
        chk(w_run | 0, 0, "P1 run"); chk(w_gate | 0, 0, "P1 gate");
        chk(w_done | 0, 0, "P1 done");

        // ---- T-P2 inert writes -------------------------------------------------
        exchange(8'h02, 8'h03);
        exchange(8'h06, 8'h00);
        exchange(8'h07, 8'h00);
        exchange(8'h08, 8'hAD);
        wticks(8);
        chk(n_pair, 4, "P2 pairs seen");
        chk(w_run | 0, 0, "P2 window inert");
        chk(w_gate | 0, 0, "P2 gate low");

        // ---- T-P3 the arm write ------------------------------------------------
        exchange(8'h01, 8'h08);
        wticks(2);
        chk(w_run | 0, 1, "P3 armed");
        chk(w_gate | 0, 1, "P3 gate high (run & ~done)");
        chk(w_done | 0, 0, "P3 not done");

        // ---- T-P4 fill to capacity + halt pathology ------------------------------
        wticks(256);
        chk(w_done | 0, 1, "P4 done at capacity");
        chk(w_gate | 0, 0, "P4 gate dropped");
        chk(w_fill, 256, "P4 count == FILL_WORDS");
        wticks(20);               // MORE ticks: must NOT wrap or resume
        chk(w_fill, 256, "P4 frozen (one-buffer-then-halt)");
        chk(w_halted | 0, 1, "P4 halted observable");

        // ---- T-P5 re-arm [A1] ----------------------------------------------------
        exchange(8'h01, 8'h08);
        wticks(2);
        chk(w_done | 0, 0, "P5 done cleared");
        chk(w_gate | 0, 1, "P5 gate back");
        // free-running wclk means a couple of legit samples may already be in:
        // the semantic claim is "restarted near zero", not "exactly zero".
        if (w_fill > 4) begin
            fails = fails + 1;
            $display("FAIL P5 count restarted: got %0d (expected <=4)", w_fill);
        end
        wticks(256);
        chk(w_done | 0, 1, "P5 halts again");

        // ---- T-P6 handshake shapes ------------------------------------------------
        // (a) two SINGLE-byte exchanges (phase-7 style, separate CS blocks)
        exchange1(8'h05);
        exchange1(8'h00);
        wticks(2);
        chk(n_single, 2, "P6a singles");
        chk(w_run | 0, 1, "P6a window untouched (still halted from P5)");
        // (b) pair-SHAPED (05,00): heuristic fires — documented ambiguity —
        //     window must stay inert on addr mismatch
        np_before = n_pair;
        exchange(8'h05, 8'h00);
        wticks(2);
        chk(n_pair, np_before + 1, "P6b pair heuristic fired");
        if (pair_a[np_before] !== 8'h05 || pair_v[np_before] !== 8'h00) begin
            fails = fails + 1; $display("FAIL P6b pair values");
        end
        chk(w_run | 0, 1, "P6b run still latched");
        chk(w_done | 0, 1, "P6b still halted");

        // ---- T-P7 three-byte exchange ---------------------------------------------
        exchange3(8'h12, 8'hAA, 8'h55);
        wticks(2);
        chk(n_ex3, 1, "P7 len-3 commit");
        if (last_b0 !== 8'h12 || last_b1 !== 8'hAA) begin
            fails = fails + 1; $display("FAIL P7 raw bytes");
        end

        // ---- T-P8 empty exchange ----------------------------------------------------
        nc_before = n_commit;
        xfer_open; xfer_close;
        wticks(2);
        chk(n_commit, nc_before, "P8 no phantom commit");
        chk(w_run | 0, 1, "P8 window state stable");

        if (fails == 0)
            $display("PASS: pipeline pads->window all clean (T-P1..T-P8); semantics carried as labeled [H]/[A] slots");
        else
            $display("FAIL: %0d checks failed", fails);
        $finish;
    end

endmodule
`default_nettype wire
