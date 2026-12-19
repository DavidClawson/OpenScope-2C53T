// ============================================================================
// tb_m28_replay.v — S2 acceptance test: the clean RTL receiver must reproduce
//                    the stock netlist FSM edge-for-edge (M28: 80/80 relations).
//
// Vectors: tb/m28_vectors.hex (lossless projection of work/stock/m28_trace.log
// via tools/m46_gen_vectors.py). Word = {18'b0, si, csn, st[13:0]}, st in
// STATE_BITS order (MSB first: R16C8_Q5..Q0, R16C9_Q5..Q0, R17C14_Q1,Q0).
//
// Replay convention mirrors tools/m28_fsm.py verify(): row i's captured state
// results from row i-1's inputs across one SCLK edge; row 0 supplies the
// power-on preload (deposited hierarchically; q5_one is constant 1 by design).
// lw tied 0 throughout — the trace was captured under the tie-0/spi policy
// (M29 equivalence argument covers CSN gating for this stimulus).
//
// Criterion: EXACT equality of all 14 state bits after every edge (stricter
// than m28's conditional relation checks by design).
// ============================================================================
`timescale 1ns / 1ps
`default_nettype none
module tb_m28_replay;

    localparam MAXROWS = 512;
    reg [31:0] vec [0:MAXROWS-1];
    integer nrows;

    reg sclk = 0, si = 0, csn = 0, lw = 0, clr = 0;
    wire [13:0] state;
    wire y_pulse, z_gate, cap, tap;
    wire [1:0] phase;
    wire [5:0] shift;

    spi_receiver #(.SIM_PRELOAD(0)) dut (
        .sclk(sclk), .si(si), .lw(lw), .clr(clr),
        .state_stock_order(state), .y_pulse(y_pulse), .z_gate(z_gate),
        .phase(phase), .shift(shift), .cap(cap), .tap(tap)
    );

    integer i, fails, fd;
    reg [13:0] expected;

    task deposit_state(input [13:0] s);
        begin
            dut.q_cnt0 = s[0];
            dut.q_cnt1 = s[1];
            dut.q0     = s[2];
            dut.q1     = s[3];
            dut.q2     = s[4];
            dut.cap_r  = s[5];
            // s[6] is the constant q5_one — not deposited
            dut.tap_r  = s[7];
            dut.sh     = s[13:8];
        end
    endtask

    initial begin
        $readmemh("m28_vectors.hex", vec);
        // count rows (readmemh fills until EOF within MAXROWS; detect trailing
        // zeros beyond file length conservatively by re-reading with $fgets? —
        // simpler: generator wrote exactly N rows; embed N via first-line
        // comment isn't machine-readable here, so we scan for a sentinel:
        // instead rely on generator writing a final 0xffffffff sentinel row.)
        nrows = 0;
        while (nrows < MAXROWS && vec[nrows] !== 32'hffffffff) nrows = nrows + 1;
        $display("tb_m28_replay: %0d vector rows", nrows);
        if (nrows < 2) begin
            $display("FAIL: no vectors loaded");
            $finish;
        end

        // row 0 = preload state (pre-edge)
        expected = vec[0][13:0];
        deposit_state(expected);
        si  = vec[0][15];
        csn = vec[0][14];
        #1;

        fails = 0;
        for (i = 1; i < nrows; i = i + 1) begin
            // drive inputs recorded BEFORE edge i (verify() convention)
            si  = vec[i-1][15];
            csn = vec[i-1][14];
            #1;
            sclk = 1'b1;               // posedge = the captured event
            #1;
            sclk = 1'b0;
            #1;
            expected = vec[i][13:0];
            if (state !== expected) begin
                fails = fails + 1;
                if (fails <= 10)
                    $display("MISMATCH row %0d: got %b want %b (phase=%b y=%b z=%b)",
                             i, state, expected, phase, y_pulse, z_gate);
            end
        end

        if (fails == 0)
            $display("PASS: %0d/%0d transitions exact (%0d captured rows) — RTL reproduces stock FSM",
                     nrows-1, nrows-1, nrows);
        else
            $display("FAIL: %0d/%0d transitions mismatched", fails, nrows-1);
        $finish;
    end

endmodule
`default_nettype wire
