// ============================================================================
// spi_receiver.v — S2 first module: faithful RTL port of the stock 2C53T
//                   GW1N-UV2 SPI SI-receiver FSM (M28 spec, 80/80 edge-verified)
//
// Lineage: every signal below maps 1:1 to a cell in the decoded stock cone
// (31 cells: 14 DFFCE + 15 LUT4 + 2 IBUF, tiles R16C8/R16C9/R17C14).
// Provenance table (stock cell -> RTL):
//   R17C14_DFFE_0/1 (2-bit phase counter, Q0=MSB, Q1=LSB, period 4)
//        -> phase[1:0]:  phase[1] <= ~phase[1];  phase[0] <= phase[0]^phase[1]
//   R17C14_LUT4_2 = count==3 pulse Y (M28 §3 verified)      -> y_pulse
//   R16C9_LUT4_6 = NOR(q0,q1,q2,LB21) gate Z (INIT=0001)    -> z_gate
//        stock LB21 carries the LW-chain signal (M29: leading hypothesis CSN);
//        tie-0 reproduces the verification trace. Input: lw.
//   R16C9_LUT4_3 (a0a0 = I0&I2; I1/I3 fan-in redundant)
//        = SI & Z                                            -> cap flop
//   R16C8_DFFE_0..5 six-stage shift, Qk' = Q(k-1) & Z,
//        Q0' = cap & Z                                       -> shift[5:0]
//   R16C9_LUT4_4 (a0a0) = shift[5] & Z                       -> tap flop
//   R16C9_DFFE_0/1/2 (q0,q1,q2): next-state LUTs 55a8/6ccc/7788 —
//        NOT exercised by the verification trace (all-zero near-fixed-point,
//        M28 §4); ported structurally from extracted minterm sets under the
//        calibrated LUT convention index = I0 + 2*I1 + 4*I2 + 8*I3
//        (calibration: a0a0->A&C, cc00->B&D, 8888->A&B, 0001->NOR4).
//        Fixed-point property preserved exactly (0 not in any minterm set).
//   R16C9_DFFE_5: D tied VCC in stock (powers up 1 by design; M28 §2)
//        -> q5 = 1'b1 constant. Included in state word at bit position 6.
//
// Acceptance test: tb/tb_m28_replay.v replays work/stock/m28_trace.log
// (80 edges captured from the stock netlist sim under the tie-0/spi policy)
// and demands EXACT equality of the 14-bit state word (stock bit order,
// MSB..LSB = R16C8_Q5..Q0, R16C9_Q5..Q0, R17C14_Q1,Q0) after every edge.
//
// Semantics notes:
//   - All flops clock on posedge sclk (stock CLK<-GB00=SCLK, CE=VCC).
//   - Stock CLEAR (LSR) lines are inactive in operation (M27/M28); a
//     synchronous clear is provided for harness convenience (clr=0 normal).
//   - INIT=0 power-on state per bitstream; SIM preload via INIT_STATE below
//     (synthesis builds should rely on GSR and drop the initial block).
//   - This is the PHYSICAL layer only: CSN framing, byte alignment and the
//     command decoder are the next S2 increment (policy_spi/m_capture layer).
// ============================================================================
`default_nettype none
module spi_receiver #(
    // Stock power-on state in trace bit order (row 0 of m28_trace.log):
    // R16C8=000000, R16C9_Q5=1 (VCC-driven D), rest 0.
    parameter [13:0] INIT_STATE = 14'b000000_100000_00,
    parameter SIM_PRELOAD = 1     // 0 for synthesis (use board GSR instead)
) (
    input  wire       sclk,   // GB00 domain: SPI clock (stock R*_CLK* <- GB00)
    input  wire       si,     // MISO/SI pad side (stock R19C18_IB via IBUF)
    input  wire       lw,     // stock LB21 carrier (LW chain; ~CSN hypo., M29/M31)
    input  wire       clr,    // sync clear (stock LSR lines; tie 0 in operation)
    output wire [13:0] state_stock_order, // observability: trace-compatible bus
    output wire       y_pulse,  // phase counter == 3 (every 4th SCLK edge)
    output wire       z_gate,   // receiver gate: ~(q0|q1|q2|lw)
    output wire [1:0] phase,    // {phase[0]=Q0(MSB), phase[1]=Q1(LSB)}
    output wire [5:0] shift,    // 6-stage deserializer walk (R16C8_Q5..Q0 => [5]..[0])
    output wire       cap,      // R16C9_Q3: SI sampled & gated
    output wire       tap       // R16C9_Q4: shift[5] delayed & gated
);

    // ---- phase counter (R17C14) -------------------------------------------
    reg q_cnt0, q_cnt1;                 // Q0 = MSB, Q1 = LSB (M28 §3)
    wire y = q_cnt0 & q_cnt1;           // R17C14_LUT4_2: count==3 pulse
    assign y_pulse = y;

    // ---- control flops q0/q1/q2 (R16C9_DFFE_0/1/2) -------------------------
    reg q0, q1, q2;
    wire z = ~(q0 | q1 | q2 | lw);      // R16C9_LUT4_6 (INIT=0001, NOR4)
    assign z_gate = z;

    // ---- data path ----------------------------------------------------------
    reg cap_r;                          // R16C9_Q3  (D: LUT4_3 a0a0 = si & z)
    reg tap_r;                          // R16C9_Q4  (D: LUT4_4 a0a0 = shift[5] & z)
    reg [5:0] sh;                       // R16C8_Q0..Q5 shift register
    wire q5_one = 1'b1;                 // R16C9_Q5: D tied VCC by design

    // ---- next-state LUTs for q0/q1/q2 (extracted INITs, calibrated conv.) ---
    // Each: out = INIT[{I3,I2,I1,I0}] with index = I0 + 2*I1 + 4*I2 + 8*I3.
    localparam [15:0] LUT_Q0 = 16'h55a8;  // I0=y,      I1=q2, I2=q1, I3=q0
    localparam [15:0] LUT_Q1 = 16'h6ccc;  // I0=y,      I1=q1, I2=q0, I3=q2
    localparam [15:0] LUT_Q2 = 16'h7788;  // I0=y,      I1=q0, I2=tapD, I3=q2
    wire tap_d = sh[5] & z;              // R16C9_LUT4_4 output (= tap_r's D)
    wire nq0 = LUT_Q0[{q0, q1, q2, y}];  // {I3,I2,I1,I0} = {q0,q1,q2,y}
    wire nq1 = LUT_Q1[{q2, q0, q1, y}];  // {I3,I2,I1,I0} = {q2,q0,q1,y}
    wire nq2 = LUT_Q2[{q2, tap_d, q0, y}]; // {I3,I2,I1,I0} = {q2,tapD,q0,y}

    // ---- sequential body (posedge sclk; stock DFFCE, CE=VCC) ---------------
    always @(posedge sclk) begin
        if (clr) begin
            q_cnt0 <= 1'b0; q_cnt1 <= 1'b0;
            q0 <= 1'b0; q1 <= 1'b0; q2 <= 1'b0;
            cap_r <= 1'b0; tap_r <= 1'b0; sh <= 6'b0;
        end else begin
            // phase counter: Q1' = !Q1 ; Q0' = Q0 ^ Q1   (R17C14 verified)
            q_cnt1 <= ~q_cnt1;
            q_cnt0 <= q_cnt0 ^ q_cnt1;
            // gate-state flops (structural LUT port; see header)
            q0 <= nq0;
            q1 <= nq1;
            q2 <= nq2;
            // deserializer chain
            cap_r <= si & z;             // R16C9_Q3
            sh[0] <= cap_r & z;          // R16C8_Q0
            sh[1] <= sh[0] & z;          // R16C8_Q1
            sh[2] <= sh[1] & z;          // R16C8_Q2
            sh[3] <= sh[2] & z;          // R16C8_Q3
            sh[4] <= sh[3] & z;          // R16C8_Q4
            sh[5] <= sh[4] & z;          // R16C8_Q5
            tap_r <= sh[5] & z;          // R16C9_Q4
        end
    end

    // ---- observability ------------------------------------------------------
    assign phase = {q_cnt0, q_cnt1};     // {Q0(MSB), Q1(LSB)}
    assign shift = sh;
    assign cap   = cap_r;
    assign tap   = tap_r;
    // state word in m28_trace.log bit order (MSB..LSB):
    assign state_stock_order = { sh[5], sh[4], sh[3], sh[2], sh[1], sh[0],
                                 q5_one,     tap_r,    cap_r,   q2,    q1,    q0,
                                 q_cnt1,     q_cnt0 };

    // ---- simulation preload (drop for synthesis; use board GSR) -------------
    generate
        if (SIM_PRELOAD) begin : g_init
            initial begin
                q_cnt0 <= INIT_STATE[0];
                q_cnt1 <= INIT_STATE[1];
                q0     <= INIT_STATE[2];
                q1     <= INIT_STATE[3];
                q2     <= INIT_STATE[4];
                cap_r  <= INIT_STATE[5];
                // INIT_STATE[7] is q5_one (constant 1) — ignored
                tap_r  <= INIT_STATE[6];
                sh     <= INIT_STATE[13:8];
            end
        end
    endgenerate

endmodule
`default_nettype wire
