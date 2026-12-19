// cap3_top.v — M65: cap2 (M64i) plus a hardware trigger, in stock's record
// format so the unmodified OpenScope firmware and its regression suite apply.
//
//   * Ring buffer. After a handover the engine writes at least PRE (512)
//     fresh samples, then arms.
//   * Trigger: CH1 (right bus) crosses L = reg 0x08 in either direction
//     ((prev < L) != (cur < L)); EXP-53/56's "code - 28" is that crossing seen
//     in the firmware's record buffer, which is raw - 28 (M65b);
//     the firmware filters the edge (trig_edge.c). Then POST (512) samples
//     including the trigger sample, then hold. The record is delivered as
//     written: oldest sample at the write pointer, trigger 512 after it.
//   * Handover (M65d): the 04 read of a held record strobes PC0, once per
//     04/05 pair (EXP-72: stock gives 1 per handover; EXP-53: 6-9 us into the
//     04 read. Ours is at the 04's last bit). The 05 read ends the handover.
//   * Hold (M65d): OFF by default, the refill starts at once. "0D" bit 4 = 1
//     freezes the buffer for HOLD osc cycles (~198 ms) first, which gives
//     stock's fill + ~202 ms cycle (EXP-72) for comparisons. Never in raw mode.
//   * Edge select (M66), "09 xx": bits 1..0 = 0 either edge (boot, as stock),
//     1 rising, 2 falling; bits 7..4 = hysteresis H in ADC counts. Rising
//     fires on the first sample >= L after one < L - H; falling on the first
//     < L after one >= L + H. Without H the ~+/-2.5 counts of noise on a slow
//     ramp fire the wrong edge. Either-edge ignores H. While averaging, H is
//     in 1/8 counts instead: the noise is that much smaller (M70).
//   * Trigger level, "08 cc ff": ff bits 7..4 = sixteenths of a count above
//     cc (M70). Optional; "08 cc" alone clears them. Only averaged samples
//     have fractions: any other sample is above L from the next whole count on.
//   * Record format (M67), "0A xx" (boots 0 = stock's format):
//     bit 1 = time order: a held record is read oldest sample first, so the
//       trigger is always at index 512. Reads during a fill stay raw.
//     bit 0 = peak detect: samples come in pairs, min at even and max at odd
//       addresses, over every ADC sample of two sample intervals. The trigger
//       then compares every ADC sample (a min/max stream would read a falling
//       step as low-then-high) and the pair holding the event is 512/513.
//       Changing it restarts the fill, so no record mixes the two formats.
//   * Trigger position (M68), "0B hh ll" = N, the samples from the trigger to
//     the end of the record, trigger included; even, 2..65534, boots 512. The
//     trigger is at index 1024 - N of a time-ordered record. The fill writes
//     1024 - N fresh samples before arming (at least 1). N > 1024 is a delay:
//     the record starts N - 1024 samples after the trigger. Writing it
//     restarts the fill, so no record mixes two positions. Raw mode ignores it.
//   * Averaging (M69), "0A xx" bit 2 (peak detect wins if both are set): a
//     sample is the mean of the first 2^k ADC samples of its interval, the
//     largest power of two that fits (64 of 100 at 0x0D .. 4096 of 5000 at
//     0x12), as 8.8 fixed point. 04/05 return the whole part, 14/15 the
//     fraction (0 in the other formats); read 14/15 before the 05, which ends
//     the handover. The trigger compares the averaged samples.
//   * A timebase change restarts the fill (M69): no record mixes two rates.
//   * Source (M66), "06 xx" bit 0: 0 = CH1, 1 = CH2 (stock's register).
//   * Raw mode ("0D" bit 3) keeps cap2's linear records: waddr restarts at 0
//     and the trigger fires on the first armed sample.
// cap2's header follows.
// cap2_top.v — M64: cap1 (M63f) plus stock's PLL and a raw bus capture.
//
// Why: cap1 clocks the AD9288 from the 25 MHz osc and the ADC converts (stop
// the clock, the bus freezes) but never follows its input, with every pad and
// bank now matching stock (M64 packer fixes). Stock clocks the ADC from its
// rPLL (CLKOUTD -> GB50 -> ODDR on IOL5B) and captures on CLKOUTD3 (GB20)
// with IDDRs, at a frequency nobody has measured (docs/09 S0).
//
// What this adds to cap1 (everything else is unchanged):
//   rPLL with stock's configuration, injected as RAW_* fields at PNR (the M42
//     flow); CLKIN is the osc net, stock's fields select the input.
//   Frequency counters: each PLL output -> 10-stage ripple /1024 -> rising
//     edges counted in the osc domain over 2^20 osc cycles. f = count x
//     24414.0625 Hz if osc is 25 MHz. LOCK level + a lock-lost flag.
//   "0D xx" widened: bits 2..0 = ADC clock source
//     0 osc/2  1 osc/4  2 held LOW  3 held HIGH
//     4 PLL CLKOUTD (stock's ADC clock)  5 CLKOUTD3  6 CLKOUT  7 CLKOUTP
//   bit 3 = RAW: write every osc cycle, no decimation; the CH2 record then
//     holds {adc_q, ph[1:0], src[2:0], 2'b0} per sample instead of the right
//     bus, so a record shows each pin across the ADC clock cycle.
//   Diagnostics (op 0x0E) bytes 13..: {lock, lock_lost, win[5:0]}, then
//     16-bit counts MSB first for CLKOUT, CLKOUTP, CLKOUTD, CLKOUTD3, OSC/1024
//     (the last is a sanity check: 2^20/1024 = 1024 exactly).
//
// cap1's header follows for the protocol and the decimated path. Its clocking
// paragraph is history: M63c moved the ADC clock to a fabric flop, and this
// file adds the PLL sources and (with -DADC_ODDR) stock's ODDR forwarding.
// | cap1_top.v — S4 step 2: CH1 captured from the real ADC, read out over the
// | protocol proven by tp_top.v (M62). First image that samples the board.
// |
// | Clocking (deliberately PLL-free; the stock PLL's output frequency has never
// | been measured, docs/09 §2.3):
// |   osc      IOL5A  25 MHz board oscillator (stock: R5C1 IBUF -> GB70)
// |   adc_clk  IOL5B  ODDR forwarding osc to the AD9288 (stock forwards its PLL
// |                   clock from the same site, R5C1_B). So the ADC converts at
// |                   the osc rate, ~25 MS/s, inside the AD9288's range.
// | Both sites are absent from the QFN48XF package table but live on the board
// | (docs/06 M45); they are constrained by site name.
// |
// | CH1 data D7..D0 (docs/06 M4: left-edge tiles top->bottom = D7->D0):
// |   IOL6A D7 (pin 4)  IOL6B D6 (pin 5)  IOL11A D5 (pin 7)  IOL11B D4 (pin 8)
// |   IOL15A D3 (site)  IOL15B D2 (site)  IOL17A D1 (pin 11) IOL17B D0 (pin 12)
// | Sampled on the FALLING edge of osc, half a period after the ADC clock rises:
// | at 25 MHz the AD9288's output delay plus pad delays (~10 ns) leaves the bus
// | settled well before it and well after the previous transition.
// |
// | Timebase: decimate the ~25 MS/s stream into a 1024-sample record. Register
// | 0x01 takes OpenScope's timebase codes (fpga_apply_timebase): if osc is
// | really 25 MHz these give the round rates its table measured against stock:
// |   0x0D /200 = 125 kS/s   0x0E /500 = 50 kS/s   0x0F /1000 = 25 kS/s
// |   0x10 /2000 = 12.5 kS/s 0x11 /5000 = 5 kS/s   0x12 /10000 = 2.5 kS/s
// |   anything else (incl. the arm write's 0x08): /2000
// | A known input tone therefore MEASURES the oscillator.
// |
// | Handshake (stock's shape, OpenScope EXP-53/54): fill 1024 samples, then
// | HOLD. A 0x04 read that returns a full record strobes DRDY (pin 32 = PC0,
// | M62) at its last bit and restarts the fill. Reads during a fill return the
// | partial buffer and do not strobe. No trigger yet: free-run.
// |
// | Readout: identical framing to tp_top.v (bytes 0..2 = {0,frames}, C3,
// | opcode; bytes 3.. = samples); SO launched on the rising SCLK edge. CH2
// | (0x05) returns a flat 0x80 for now. Other opcodes return "TP01" (so the
// | post-arm 0x03 status still reads C3 03 54 50).
`default_nettype none
module cap3_top #(parameter WBITS = 20, parameter HOLD = 4950000) (
    input  wire       sclk,
    input  wire       si,
    input  wire       csn,
    output wire       so,
    output wire       drdy_n,
    input  wire       osc,
    output wire       adc_clk,
    input  wire [7:0] adc_d,
    input  wire [7:0] adc2_d,                    // M63d: right-edge bus, order unknown
    // M63f: stock drives IOR1A (pin 36) as an output (R1C20_OBUF_A, input
    // undriven in the unpacked netlist, so some fixed level) and reads IOR1B
    // and IOB7B. Candidate ADC/front-end control. "0C xx": bit1 = drive,
    // bit0 = level; boots undriven.
    inout  wire       ior1a,
    input  wire       ior1b,
    input  wire       iob7b
);
    // M65c: CH1's bit 7 is IOR1B (stock's IDDR pad there), not the IOR15A
    // placeholder the pin file gives adc2_d[7], which reads a constant 1.
    // Proven by a DAC1 sweep: {IOR1B, low 7} runs 0..255 monotonically.
    wire [7:0] adc2 = {ior1b, adc2_d[6:0]};

    localparam [15:0] LAST_BIT = 16'd1027 * 16'd8 - 16'd1;

    // ======================= SCLK domain: protocol ==========================
    reg [15:0] cnt;
    initial cnt = 16'd0;                          // GSR value; CSN never rises before frame 1
    // M63: the async clear goes through one LUT. csn arrives on a clock-capable
    // pin, so nextpnr routes it straight off the IBUF on long-wire segments, and
    // apicula's GW1N-2 segment map is derived from GW1N-1, never validated. M62
    // (tp_top) landed on segment 1 and worked; the first cap1 build landed on
    // segment 0 and the counter clear did not reach (bench: reads came back as
    // the fill pattern shifted, opcode never decoded, PC0 silent). A LUT driver
    // makes it an ordinary fabric net. Timing is irrelevant: it only has to
    // settle while CS is high.
    wire csn_r;
`ifdef SIM_BEHAV
    assign csn_r = csn;
`else
    LUT1 #(.INIT(2'b10)) u_csn_buf (.I0(csn), .F(csn_r));
`endif
    always @(posedge sclk or posedge csn_r)
        if (csn_r) cnt <= 16'd0;
        else     cnt <= cnt + 16'd1;

    reg [6:0] sr;
    reg [7:0] op, reg01, reg08;
    reg [3:0] reg08f;                             // M70: sixteenths of the level
    reg [3:0] mode;                               // M64: {raw, src[2:0]}, "0D xx"
    reg       holden;                             // M65d: "0D xx" bit 4
    reg [7:0] reg09;                              // M66: {H, 2'b0, edge}
    reg       src;                                // M66: "06 xx" bit 0
    reg [2:0] reg0a;                              // M67: {M69 average, time order, peak detect}
    initial reg0a = 3'd0;
    reg [15:1] npost;                             // M68: "0B hh ll", bit 0 is always 0
    reg        pos_tog;                           // toggles with every write of it
    initial begin npost = 15'd256; pos_tog = 1'b0; end
    initial begin mode = 4'd0; holden = 1'b0; reg09 = 8'h00; src = 1'b0; end
    // M63f: IOR1A {drive, level}. M64h: bit 2 = drive IOR1A with the INVERSE
    // of the ADC clock. Stock makes IOR1A an ODDR (D0=0, D1=1) on CLKOUTD, the
    // same clock as the IOL5B ODDR (D0=1, D1=0): an antiphase converter clock,
    // presumably the AD9288's second encode input. apicula has no IOLOGIC bel
    // at (0,19), so this forwards it through the fabric instead.
    reg [2:0] ctl0c;
`ifdef IOR1A_CLK_DEFAULT
    initial ctl0c = 3'b100;
`else
    initial ctl0c = 3'd0;
`endif
    reg  adc_mux;
    assign ior1a = ctl0c[2] ? ~adc_mux : ctl0c[1] ? ctl0c[0] : 1'bz;
    reg [6:0] frames;
    reg       full_s1, full_s2, fvalid, rd_tog, drdy;
    reg       ack_tog, ack_s1, ack_s2;               // M65: refill acknowledged (osc -> sclk)
    initial begin
        op = 8'h00; reg01 = 8'h10; reg08 = 8'hAD; reg08f = 4'd0; frames = 7'd0;
        full_s1 = 1'b0; full_s2 = 1'b0; fvalid = 1'b0; rd_tog = 1'b0; drdy = 1'b0;
        ack_tog = 1'b0; ack_s1 = 1'b0; ack_s2 = 1'b0;
    end
    wire full;                                    // osc domain, below
    reg        full_r;                            // M65: declared early (diag byte 8)
    reg [9:0]  pre;
    reg [15:0] post;
    reg        armed, hit;
    reg [11:0] prev1;
    reg [9:0]  waddr, base3;
    initial base3 = 10'h3FD;
    // PLL counter results (osc domain, below), read quasi-statically
    reg [5:0]  win;
    reg [15:0] f_out, f_outp, f_outd, f_outd3, f_osc;
    reg        lock_s, lock_lost;
    // osc-domain diagnostics, read quasi-statically in the 0x05 window
    reg [7:0] d_r, seen1, seen0, fills, d2_r, seen1b, seen0b;
    initial begin d_r = 8'h00; seen1 = 8'h00; seen0 = 8'h00; fills = 8'h00;
                  d2_r = 8'h00; seen1b = 8'h00; seen0b = 8'h00; end
    always @(posedge sclk) begin
        sr      <= {sr[5:0], si};
        full_s1 <= full;                          // sync; settled by edge 7
        full_s2 <= full_s1;
        ack_s1  <= ack_tog; ack_s2 <= ack_s1;      // same settling as full
        if (!csn && cnt == 16'd7) begin
            op     <= {sr, si};
            // M65: a record handed over by a 05 read stays invalid until the osc
            // domain has acknowledged the refill (it clears `full` in the same cycle)
            fvalid <= full_s2 && (ack_s2 == rd_tog);
            if ({sr, si} == 8'h04) frames <= frames + 7'd1;
        end
        if (!csn && cnt == 16'd15 && op == 8'h01)
            reg01 <= {sr, si};                    // timebase write "01 xx"
        // M65: trigger level "08 cc"; M70: "08 cc ff". Between the two bytes the
        // osc domain sees cc.0, for one SPI byte.
        if (!csn && cnt == 16'd15 && op == 8'h08) begin
            reg08  <= {sr, si};
            reg08f <= 4'd0;
        end
        if (!csn && cnt == 16'd23 && op == 8'h08)
            reg08f <= sr[6:3];
        if (!csn && cnt == 16'd15 && op == 8'h06)
            src   <= si;
        if (!csn && cnt == 16'd15 && op == 8'h09)
            reg09 <= {sr, si};
        if (!csn && cnt == 16'd15 && op == 8'h0A)
            reg0a <= {sr[1:0], si};
        // M68: the osc domain may use a half-written value; pos_tog then
        // restarts the fill, which throws away whatever that did.
        if (!csn && cnt == 16'd15 && op == 8'h0B)
            npost[15:8] <= {sr, si};
        if (!csn && cnt == 16'd23 && op == 8'h0B) begin
            npost[7:1] <= sr;
            pos_tog    <= ~pos_tog;
        end
        // M67: start address. waddr is frozen while a record is held (fvalid)
        if (!csn && cnt == 16'd8)
            base3 <= (fvalid && reg0a[1]) ? waddr - 10'd3 : 10'h3FD;
        if (!csn && cnt == 16'd15 && op == 8'h0C)
            ctl0c <= {sr[1:0], si};
        if (!csn && cnt == 16'd15 && op == 8'h0D)
            {holden, mode} <= {sr[3:0], si};      // low 5 bits of "0D xx"
        if (!csn && cnt == 16'd0)
            drdy <= 1'b0;
        else if (!csn && cnt == LAST_BIT && (op == 8'h04 || op == 8'h05) && fvalid) begin
            if (op == 8'h04) drdy   <= 1'b1;      // M65d: one strobe per pair, on the 04
            else             rd_tog <= ~rd_tog;   // M65: handover ends after the 05
        end
    end
    assign drdy_n = ~drdy;

    // Record read: rdata after edge e holds sample ((e + 2) >> 3) - 3, i.e.
    // the byte whose bits launch on edges 8k-1 .. 8k+6.
    // M69: {whole, fraction}; the fraction uses the half of each block RAM
    // that 1024 x 8 left empty.
    reg  [15:0] mem [0:1023];
    reg  [15:0] rd1;
    wire [7:0]  rdata  = op[4] ? rd1[7:0] : rd1[15:8];
    wire [15:0] c2    = cnt + 16'd2;
    wire [9:0]  raddr = c2[12:3] + base3;       // base3 = start - 3
    always @(posedge sclk) rd1 <= mem[raddr];
    reg  [15:0] mem2 [0:1023];
    reg  [15:0] rd2;
    wire [7:0]  rdata2 = op[4] ? rd2[7:0] : rd2[15:8];
    always @(posedge sclk) rd2 <= mem2[raddr];

    wire [15:0] j    = cnt + 16'd1;
    wire [12:0] bidx = j[15:3];
    wire [2:0]  bpos = 3'd7 - j[2:0];
    reg  [7:0]  bval;
    // M65d: the diagnostic byte is selected one edge early (c2 = next edge's j),
    // like rdata: the full mux into so_q was the slowest SCLK path (~63 MHz).
    reg  [7:0]  diag_q;
    always @(posedge sclk) case (c2[15:3])
                 13'd3:   diag_q <= 8'hA5;
                 13'd4:   diag_q <= seen1;   // left bus (CH1 record)
                 13'd5:   diag_q <= seen0;
                 13'd6:   diag_q <= seen1b;  // right bus (CH2 record)
                 13'd7:   diag_q <= seen0b;
                 13'd8:   diag_q <= {armed, hit, full_r, holden, mode};
                 13'd9:   diag_q <= d_r;
                 13'd10:  diag_q <= d2_r;
                 13'd11:  diag_q <= fills;
                 13'd12:  diag_q <= {iob7b, ior1b, ior1a, reg0a[1:0], ctl0c};
                 13'd13:  diag_q <= {lock_s, lock_lost, win};
                 13'd14:  diag_q <= f_out[15:8];
                 13'd15:  diag_q <= f_out[7:0];
                 13'd16:  diag_q <= f_outp[15:8];
                 13'd17:  diag_q <= f_outp[7:0];
                 13'd18:  diag_q <= f_outd[15:8];
                 13'd19:  diag_q <= f_outd[7:0];
                 13'd20:  diag_q <= f_outd3[15:8];
                 13'd21:  diag_q <= f_outd3[7:0];
                 13'd22:  diag_q <= f_osc[15:8];
                 13'd23:  diag_q <= f_osc[7:0];
                 13'd24:  diag_q <= npost[15:8];
                 13'd25:  diag_q <= {npost[7:1], 1'b0};
                 13'd26:  diag_q <= {5'b10000, reg0a};
                 13'd27:  diag_q <= reg08;
                 13'd28:  diag_q <= {reg08f, 4'd0};
                 default: diag_q <= 8'h80;
    endcase
    always @* begin
        if (bidx == 13'd0)      bval = {1'b0, frames};
        else if (bidx == 13'd1) bval = 8'hC3;
        else if (bidx == 13'd2) bval = op;
        else case (op)
            8'h04, 8'h14: bval = rdata;
            8'h05, 8'h15: bval = rdata2;
            8'h0E:   bval = diag_q;
            default: case (bidx[1:0])
                         2'd3: bval = 8'h54;
                         2'd0: bval = 8'h50;
                         2'd1: bval = 8'h30;
                         default: bval = 8'h31;
                     endcase
        endcase
    end

    reg so_q;
    initial so_q = 1'b0;
    always @(posedge sclk or posedge csn_r)
        if (csn_r) so_q <= 1'b0;
        else     so_q <= bval[bpos];
    assign so = csn ? 1'b1 : so_q;

    // ======================= OSC domain: capture ============================
    // M63c: the first build forwarded osc through an ODDR (stock's shape, but
    // stock clocks it from a PLL spine). The ADC never answered: CH1 codes did
    // not move for DC steps of -1..+2 V. apicula's GW1N-2 IOLOGIC is as
    // unvalidated as its segment map, so the ADC clock now comes from a plain
    // fabric flop, with the rate selectable over SPI ("0D xx"):
    //   0 = osc/2 (12.5 MHz)  1 = osc/4  2 = held LOW  3 = held HIGH
    // 2 and 3 are the negative controls: an unclocked AD9288 must freeze.
    // The sample is taken on the osc edge where the ADC clock falls, i.e. a
    // full osc period (40 ns) after it rose; AD9288 tPD is a few ns.
    reg [3:0] m1, m2;
    reg [1:0] ph;
    reg       adc_q;
    initial begin m1 = 4'd0; m2 = 4'd0; ph = 2'd0; adc_q = 1'b0; end
    wire [1:0] phn = ph + 2'd1;
    always @(posedge osc) begin
        m1 <= mode; m2 <= m1;
        ph <= phn;
        adc_q <= (m2[2:0] == 3'd0) ? phn[0] : (m2[2:0] == 3'd1) ? phn[1] : (m2[2:0] == 3'd3);
    end
    // ADC clock: fabric divider (0-3) or a PLL output (4-7). The select is the
    // SCLK-domain register, quasi-static; a glitch when it changes is harmless.
    wire clkout, clkoutp, clkoutd, clkoutd3, lock;
    always @* case (mode[2:0])
        3'd4:    adc_mux = clkoutd;
        3'd5:    adc_mux = clkoutd3;
        3'd6:    adc_mux = clkout;
        3'd7:    adc_mux = clkoutp;
        default: adc_mux = adc_q;
    endcase
`ifdef ADC_ODDR
    // M64e: stock's exact forwarding: IOL5B ODDR (D0=1, D1=0) clocked by
    // CLKOUTD (TRPLL0CLK2 -> SPINE21 -> GB50 in stock). "0D" bits 2..0 no
    // longer select the ADC clock in this build.
`ifdef SIM_BEHAV
    assign adc_clk = clkoutd;
`else
    ODDR u_adc_oddr (.D0(1'b1), .D1(1'b0), .TX(1'b0), .CLK(clkoutd), .Q0(adc_clk), .Q1());
`endif
`else
    assign adc_clk = adc_mux;
`endif
    wire raw  = m2[3];
    reg        he1, he2, holding;                 // M65d
    reg [22:0] hcnt;
    initial begin he1 = 1'b0; he2 = 1'b0; holding = 1'b0; hcnt = 23'd0; end
    wire s_en = raw ? 1'b1 : (m2[2:0] == 3'd1) ? (ph == 2'd3) : ph[0];

    always @(posedge osc) if (s_en) begin d_r <= adc_d; d2_r <= adc2; end

    reg [7:0]  tb1, tb2;
    reg [11:0] lv1, lv2;                          // M70: 8.4, as everything it is compared with
    // M65 trigger state (osc domain)
    initial begin pre = 10'd0; post = 16'd0; armed = 1'b0; hit = 1'b0; prev1 = 12'h000;
                  lv1 = 12'hAD0; lv2 = 12'hAD0; end
    // M65b: the comparator sees the RAW ADC byte against reg 0x08. The -28 of
    // EXP-56 is the firmware's own record offset (FPGA_ADC_OFFSET): the record
    // buffer is raw - 28, so the trigger lands at code - 28 THERE.
    wire [11:0] lvl  = lv2;
    reg        tog1, tog2, tog3;
    reg [13:0] div;
    reg        we;
    reg [7:0]  wdata, wdata2;
    reg [7:0]  wfr, wfr2;                         // M69: their fractions
    // M66: the trigger looks at the selected channel's sample being written
    reg [7:0]  eg1, eg2;
    reg [11:0] lo, hi;
    reg        src1, src2, qlo, qhi, pv;
    initial begin eg1 = 8'h00; eg2 = 8'h00; lo = 12'hAD0; hi = 12'hAD0; src1 = 1'b0; src2 = 1'b0;
                  qlo = 1'b0; qhi = 1'b0; pv = 1'b0; end
    // M67 peak detect: d2_r / d_r are the previous ADC sample (one s_en old)
    reg  [2:0] fm1, fm2;
    reg        fl, pfirst;
    reg  [7:0] mn1, mx1, mn2, mx2, hx1, hx2;
    initial begin fm1 = 3'd0; fm2 = 3'd0; fl = 1'b0; pfirst = 1'b1; mn1 = 8'd0; mx1 = 8'd0;
                  mn2 = 8'd0; mx2 = 8'd0; hx1 = 8'd0; hx2 = 8'd0; end
    wire       pk    = fm2[0] && !raw;
    wire [7:0] mn1n  = (pfirst || d2_r < mn1) ? d2_r : mn1;
    wire [7:0] mx1n  = (pfirst || d2_r > mx1) ? d2_r : mx1;
    wire [7:0] mn2n  = (pfirst || d_r  < mn2) ? d_r  : mn2;
    wire [7:0] mx2n  = (pfirst || d_r  > mx2) ? d_r  : mx2;
    wire       te    = pk ? s_en : we;            // trigger looks at every ADC sample
    wire [11:0] ts   = pk ? {src2 ? d_r : d2_r, 4'd0}
                          : src2 ? {wdata2, wfr2[7:4]} : {wdata, wfr[7:4]};   // fractions are 0 unless averaging
    wire       lt    = ts < lvl;
    wire       fire  = (eg2[1:0] == 2'd1) ? (qlo && !lt) :
                       (eg2[1:0] == 2'd2) ? (qhi &&  lt) :
                                            (pv && ((prev1 < lvl) != lt));
    initial begin
        tb1 = 8'h10; tb2 = 8'h10; tog1 = 1'b0; tog2 = 1'b0; tog3 = 1'b0;
        div = 14'd0; waddr = 10'd0; we = 1'b0; full_r = 1'b0; wdata = 8'h00;
    end
    // M64i: `dec` is per osc cycle (25 MS/s); since cap2 a sample is taken
    // once per ADC clock (s_en), i.e. 12.5 MS/s, or 6.25 MS/s at osc/4. Scale
    // the divider so the record rate matches the timebase label.
    reg [13:0] dec;
    wire [13:0] dec_eff = raw ? 14'd1 : (m2[2:0] == 3'd1) ? (dec >> 2) : (dec >> 1);
    always @* if (raw) dec = 14'd1; else case (tb2)
        8'h0D:   dec = 14'd200;
        8'h0E:   dec = 14'd500;
        8'h0F:   dec = 14'd1000;
        8'h11:   dec = 14'd5000;
        8'h12:   dec = 14'd10000;
        default: dec = 14'd2000;
    endcase

    // M69 averaging. Sum the first 2^k samples of the interval, then shift left
    // 12 - k times in the time left over, so the mean is always the top 16 of
    // 20 bits. The adder's carry into the upper half waits for the osc cycle
    // between two samples: 8 + 12 bits instead of a 20-bit ripple.
    reg         av;                               // averaging in force
    reg  [13:0] nsum;                             // ones above the 2^k range
    reg  [2:0]  nsh, shl;
    reg  [7:0]  alo1, alo2;
    reg         acy1, acy2;
    reg  [11:0] ahi1, ahi2;
    initial begin av = 1'b0; shl = 3'd0; alo1 = 8'd0; alo2 = 8'd0; acy1 = 1'b0; acy2 = 1'b0;
                  ahi1 = 12'd0; ahi2 = 12'd0; wfr = 8'd0; wfr2 = 8'd0; end
    always @* case (tb2)
        8'h0D:   begin nsum = 14'h3FC0; nsh = 3'd6; end      //   64 of  100
        8'h0E:   begin nsum = 14'h3F80; nsh = 3'd5; end      //  128 of  250
        8'h0F:   begin nsum = 14'h3F00; nsh = 3'd4; end      //  256 of  500
        8'h11:   begin nsum = 14'h3800; nsh = 3'd1; end      // 2048 of 2500
        8'h12:   begin nsum = 14'h3000; nsh = 3'd0; end      // 4096 of 5000
        default: begin nsum = 14'h3E00; nsh = 3'd3; end      //  512 of 1000
    endcase
    wire        summing = ~|(div & nsum);
    wire [11:0] hyst = av ? {7'd0, eg2[7:4], 1'b0} : {4'd0, eg2[7:4], 4'd0};

    // M68 trigger position
    reg         pt1, pt2, pt3;
    initial begin pt1 = 1'b0; pt2 = 1'b0; pt3 = 1'b0; end
    wire [15:0] nn      = raw ? 16'd512 : {npost, 1'b0};
    wire [9:0]  prelast = (|nn[15:10]) ? 10'd0 : ~nn[9:0];    // 1023 - N, not below 0
    wire [15:0] postn   = post + 16'd1;
    wire        last    = we && hit && postn == nn;           // writing the record's last sample

    always @(posedge osc) begin
        pt1  <= pos_tog; pt2 <= pt1; pt3 <= pt2;
        tb1  <= reg01;  tb2  <= tb1;              // quasi-static; 2-flop sync
        lv1  <= {reg08, reg08f};  lv2  <= lv1;
        tog1 <= rd_tog; tog2 <= tog1; tog3 <= tog2;
        he1  <= holden; he2  <= he1;
        eg1  <= reg09;  eg2  <= eg1;
        src1 <= src;    src2 <= src1;
        fm1  <= reg0a;  fm2  <= fm1;
        lo   <= (lv2 > hyst) ? lv2 - hyst : 12'h010;
        hi   <= (lv2 > 12'hFF0 - hyst) ? 12'hFF0 : lv2 + hyst;
        // osc/4 (a diagnostic ADC clock) halves the samples per interval: no averaging
        av   <= fm2[2] && !fm2[0] && !raw && m2[2:0] != 3'd1;
        we   <= 1'b0;
        if (!s_en) begin
            ahi1 <= ahi1 + {11'd0, acy1}; acy1 <= 1'b0;
            ahi2 <= ahi2 + {11'd0, acy2}; acy2 <= 1'b0;
        end
        if (tog3 != tog2 || fm1[0] != fm2[0] || fm1[2] != fm2[2] || tb1 != tb2 || pt3 != pt2) begin  // pair read: hold, then refill
            fl <= 1'b0; pfirst <= 1'b1;
            alo1 <= 8'd0; ahi1 <= 12'd0; acy1 <= 1'b0; shl <= nsh;
            alo2 <= 8'd0; ahi2 <= 12'd0; acy2 <= 1'b0;
            holding <= he2 && !raw; hcnt <= 23'd0;
            full_r <= 1'b0; div <= 14'd0; ack_tog <= tog2;
            if (raw) waddr <= 10'd0;              // M65: ring continues (stock); raw stays linear
            pre <= 10'd0; post <= 16'd0; armed <= 1'b0; hit <= 1'b0;
            qlo <= 1'b0; qhi <= 1'b0; pv <= 1'b0;
            seen1 <= 8'h00; seen0 <= 8'h00; fills <= fills + 8'd1;
            seen1b <= 8'h00; seen0b <= 8'h00;
        end else if (holding) begin               // M65d: buffer frozen, nothing armed
            hcnt <= hcnt + 23'd1;
            if (hcnt == HOLD - 1 || raw || !he2) holding <= 1'b0;
        end else begin
            if (s_en) begin seen1 <= seen1 | adc_d; seen0 <= seen0 | ~adc_d;
                            seen1b <= seen1b | adc2; seen0b <= seen0b | ~adc2; end
            if (te) begin
                prev1 <= ts; pv <= 1'b1;
                if (pk && armed && fire) fl <= 1'b1;
                // qualified = seen beyond the hysteresis band since the last crossing
                if (!lt) qlo <= 1'b0; else if (ts < lo)  qlo <= 1'b1;
                if (lt)  qhi <= 1'b0; else if (ts >= hi) qhi <= 1'b1;
            end
            if (we) begin
                waddr <= waddr + 10'd1;
                if (!armed) begin
                    pre <= pre + 10'd1;
                    if (pre == prelast) armed <= 1'b1;        // enough fresh pre-trigger samples
                end else if (!hit) begin
                    if (raw || (pk ? (fl && !waddr[0]) : fire)) begin hit <= 1'b1; post <= 16'd1; end
                end else begin
                    post <= postn;
                    if (last) full_r <= 1'b1;                 // trigger + N-1 more
                end
            end
            if (lv1 != lv2 || src1 != src2) begin     // history is for the old setting
                qlo <= 1'b0; qhi <= 1'b0; pv <= 1'b0; fl <= 1'b0;
            end
            if (s_en) begin
                mn1 <= mn1n; mx1 <= mx1n; mn2 <= mn2n; mx2 <= mx2n; pfirst <= 1'b0;
            end
            if (s_en && !full_r && !last) begin
                if (summing) begin
                    {acy1, alo1} <= {1'b0, alo1} + {1'b0, d2_r};
                    {acy2, alo2} <= {1'b0, alo2} + {1'b0, d_r};
                end else if (shl != 3'd0) begin
                    {ahi1, alo1} <= {ahi1[10:0], alo1, 1'b0};
                    {ahi2, alo2} <= {ahi2[10:0], alo2, 1'b0};
                    shl <= shl - 3'd1;
                end
                if (div >= dec_eff - 14'd1) begin
                    alo1 <= 8'd0; ahi1 <= 12'd0; acy1 <= 1'b0; shl <= nsh;
                    alo2 <= 8'd0; ahi2 <= 12'd0; acy2 <= 1'b0;
                    wfr  <= av ? {ahi1[3:0], alo1[7:4]} : 8'd0;
                    wfr2 <= av ? {ahi2[3:0], alo2[7:4]} : 8'd0;
                    // M64i: CH1 is the RIGHT bus (IOR1A-clocked), CH2 the left
                    div <= 14'd0; we <= 1'b1; wdata <= adc2;
                    wdata2 <= raw ? {adc_q, ph, m2[2:0], 2'b00} : adc_d;
                    if (pk && !waddr[0]) begin       // window ends: min now, max next
                        wdata <= mn1n; wdata2 <= mn2n; hx1 <= mx1n; hx2 <= mx2n;
                        pfirst <= 1'b1;
                    end else if (pk) begin
                        wdata <= hx1; wdata2 <= hx2;
                    end else if (av) begin
                        wdata <= ahi1[11:4]; wdata2 <= ahi2[11:4];
                    end
                end else
                    div <= div + 14'd1;
            end
        end
    end
    always @(posedge osc) if (we) mem[waddr] <= {wdata, wfr};
    always @(posedge osc) if (we) mem2[waddr] <= {wdata2, wfr2};
    assign full = full_r;

    // ======================= PLL + frequency counters =======================
    // Stock's rPLL. The parameters below only satisfy yosys' generic rPLL
    // model; build.sh replaces the whole configuration with the 39 fields
    // decoded from stock's tile (RAW_* injection, gowin_pack M41 path). The
    // dynamic-adjust ports stay unconnected (M42: tying them collides with the
    // arch's default rail arcs).
    rPLL #(
        .FCLKIN("25.0"), .IDIV_SEL(0), .FBDIV_SEL(1), .ODIV_SEL(8)
    ) u_pll (
        .CLKIN(osc), .CLKFB(1'b0), .RESET(1'b0), .RESET_P(1'b0),
        .FBDSEL(), .IDSEL(), .ODSEL(), .PSDA(), .DUTYDA(), .FDLY(),
        .CLKOUT(clkout), .CLKOUTP(clkoutp), .CLKOUTD(clkoutd),
        .CLKOUTD3(clkoutd3), .LOCK(lock)
    );

    wire d_out, d_outp, d_outd, d_outd3, d_osc;
    rdiv1024 u_r0 (.clk(clkout),   .msb(d_out));
    rdiv1024 u_r1 (.clk(clkoutp),  .msb(d_outp));
    rdiv1024 u_r2 (.clk(clkoutd),  .msb(d_outd));
    rdiv1024 u_r3 (.clk(clkoutd3), .msb(d_outd3));
    rdiv1024 u_r4 (.clk(osc),      .msb(d_osc));

    // Count rising edges of each /1024 signal over 2^20 osc cycles (41.9 ms).
    reg [WBITS-1:0] wcnt;
    reg [2:0]  s0, s1, s2, s3, s4;
    reg [15:0] c_out, c_outp, c_outd, c_outd3, c_osc;
    reg [1:0]  lk;
    initial begin
        wcnt = {WBITS{1'b0}}; win = 6'd0; s0 = 3'd0; s1 = 3'd0; s2 = 3'd0; s3 = 3'd0; s4 = 3'd0;
        c_out = 16'd0; c_outp = 16'd0; c_outd = 16'd0; c_outd3 = 16'd0; c_osc = 16'd0;
        f_out = 16'd0; f_outp = 16'd0; f_outd = 16'd0; f_outd3 = 16'd0; f_osc = 16'd0;
        lk = 2'd0; lock_s = 1'b0; lock_lost = 1'b0;
    end
    wire e0 = s0[1] & ~s0[2], e1 = s1[1] & ~s1[2], e2 = s2[1] & ~s2[2],
         e3 = s3[1] & ~s3[2], e4 = s4[1] & ~s4[2];
    always @(posedge osc) begin
        s0 <= {s0[1:0], d_out};  s1 <= {s1[1:0], d_outp}; s2 <= {s2[1:0], d_outd};
        s3 <= {s3[1:0], d_outd3}; s4 <= {s4[1:0], d_osc};
        lk <= {lk[0], lock};
        lock_s <= lk[1];
        if (lock_s && !lk[1]) lock_lost <= 1'b1;
        wcnt <= wcnt + 1'b1;
        if (&wcnt) begin
            f_out <= c_out; f_outp <= c_outp; f_outd <= c_outd;
            f_outd3 <= c_outd3; f_osc <= c_osc; win <= win + 6'd1;
            c_out <= {15'd0, e0}; c_outp <= {15'd0, e1}; c_outd <= {15'd0, e2};
            c_outd3 <= {15'd0, e3}; c_osc <= {15'd0, e4};
        end else begin
            c_out <= c_out + e0; c_outp <= c_outp + e1; c_outd <= c_outd + e2;
            c_outd3 <= c_outd3 + e3; c_osc <= c_osc + e4;
        end
    end
endmodule

// 10-stage ripple divider: works at any input rate a single flop can toggle
// at, because each later stage only sees the previous stage's output.
module rdiv1024 (input wire clk, output wire msb);
    reg [9:0] q;
    initial q = 10'd0;
    always @(posedge clk) q[0] <= ~q[0];
    genvar i;
    generate for (i = 1; i < 10; i = i + 1) begin : g
        always @(negedge q[i-1]) q[i] <= ~q[i];
    end endgenerate
    assign msb = q[9];
endmodule
`default_nettype wire
