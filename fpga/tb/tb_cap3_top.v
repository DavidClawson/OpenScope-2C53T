// tb_cap3_top.v — M65 trigger contract against rtl/cap3_top.v.
//
// ADC model: CH1 (right bus) is a triangle between 40 and 215 that moves one
// count every 64 ADC clocks (12.5 MHz at "0D 00"), so at timebase 0x0D
// (125 kS/s, /100) it moves ~1 count per sample and a period is ~350 samples.
// CH2 (left bus) is its inverse. Checks, in the order the firmware meets them:
//   T1  first fill: no strobe while filling; a strobe once triggered
//   T2  the held record: exactly one seam (the write pointer), and after
//       un-rotating, CH1 crosses L = reg08 (raw) between index 511 and 512
//   T3  one strobe per 04/05 pair, on the 04 (M65d); CH2 = ~CH1 everywhere (the 05 read is
//       taken from the same held record: no refill between the two reads)
//   T4  right after a pair: no strobe, and the held record is still there;
//       the first new sample is written HOLD osc cycles after the pair
//   T4b "0D 00" (the boot value) turns the hold off: new samples at once
//   T8  edge select with noise on the ramp: "09 41" only rising, "09 42" only
//       falling; "09 41" with the level moved onto the signal does not misfire
//   T9  source CH2 ("06 01"): CH2 rising = CH1 falling at the trigger
//   T5  level above the signal: no strobe for 30 ms; back down: strobes again
//   T6  both edges fire (either-edge trigger, as stock)
//   T10 time order ("0A 02"): seam at index 0, crossing at 511/512
//   T11 peak detect ("0A 03"): a pulse ONE ADC sample wide (1/100 of a sample
//       interval) is invisible without it, and fires and shows with it
//   T12 peak detect on a square: "rising" never fires on a falling step
//   T13 switching format drops a record already held in the old format
//   T14 trigger position ("0B hh ll"): every record is exactly the 1024 samples
//       ending N after the trigger, from one fill, for N = 16 .. 3000, with and
//       without peak detect; a change drops a record already held
//   T15 averaging ("0A 06"): at every timebase each sample is the mean of 2^k
//       consecutive ADC samples at a fixed place in its interval, to 1/256
//       count, full scale included; 14/15 return the fractions of the record
//       04/05 return; it drops a record held in the old format, and off again
//       returns zero fractions
//   T16 a timebase change drops a held record
//   T17 a trigger level between two counts ("08 cc ff") on a 3-count averaged
//       triangle: fires between the two averaged samples either side of it,
//       both edges; "08 cc" alone clears the fraction; plain samples ignore it
//   T18 every slow rate (07, 09..14): samples are the right number of converter
//       readings apart, plain and averaged
//   T19 the fast engine (00..06, 08): data is a sawtooth that steps once per
//       converter clock, so a record must climb by exactly 1, 2, 5 or 25 per
//       sample, with the trigger where the position says; pair, strobe, edge,
//       source, level, position, both clock edges, dropped records, and back
//   T21 request ("0C xx") with the level off the signal: one whole record from
//       one fill, marked; at any moment of the fill, at every rate, position
//       and format; a trigger that came first is neither marked nor cut short;
//       a request does not outlive its record
//   T7  raw mode (with a position set, which it must ignore) still gives cap2's linear record
`timescale 1ns/1ps
module tb;
    parameter HOLD = 125000;                              // 5 ms; build.sh also runs the real value
    reg sclk = 1, si = 1, csn = 1, osc = 0;
    wire so, drdy_n, adc_clk;
    reg  [7:0] adc2_d = 40;
    wire [7:0] adc_d = ~adc2_d;
    wire ior1a;
    pullup(ior1a);
    reg [5:0] sub = 0;
    reg       up = 1;
    reg [7:0] tri_v = 40;
    reg       counter_mode = 0;
    reg [7:0] ctr = 0;
    reg       noisy = 0;                                 // T8: -2..+2 counts per sample
    integer   nseed = 7;
    reg [2:0] shape = 0;                                 // 4: 127..130, the parts of a count by dithering
    integer   sv = 0, se = 0, sup = 1, sq;               // 1/16384 counts
                                                         // 0 triangle, 1 glitch, 2 square
    integer   gc = 0;
    cap3_top #(.WBITS(14), .HOLD(HOLD)) dut(.sclk(sclk), .si(si), .csn(csn), .so(so), .drdy_n(drdy_n),
                 .osc(osc), .adc_clk(adc_clk), .adc_d(adc_d), .adc2_d({1'b1, adc2_d[6:0]}),   // pad 7 = stuck placeholder, as on the board
                
                 .ior1a(ior1a), .ior1b(adc2_d[7]), .iob7b(1'b0));
    always #20 osc = ~osc;                               // 25 MHz
    always @(posedge adc_clk) begin
        ctr = ctr + 1;
        sub = sub + 1;
        if (sub == 0) begin
            if (up) begin if (tri_v == 215) begin up = 0; tri_v = 214; end else tri_v = tri_v + 1; end
            else    begin if (tri_v == 40)  begin up = 1; tri_v = 41;  end else tri_v = tri_v - 1; end
        end
        gc = (gc == 19999) ? 0 : gc + 1;
        if (sup) begin sv = sv + 3; if (sv >= 49152) sup = 0; end else begin sv = sv - 3; if (sv <= 0) sup = 1; end
        sq = (sv + se) >>> 14; se = sv + se - (sq << 14);
        adc2_d <= #6 (counter_mode ? ctr : shape == 1 ? (gc == 37 ? 8'd200 : 8'd60) :
                      shape == 2 ? (gc < 10037 ? 8'd60 : 8'd200) : shape == 3 ? 8'd255 : shape == 4 ? 8'd127 + sq[7:0] : noisy ? tri_v + $dist_uniform(nseed, 0, 4) - 2 : tri_v);
    end

    integer errors = 0, drdy_falls = 0;
    always @(negedge drdy_n) drdy_falls = drdy_falls + 1;
    reg [7:0] rx [0:1100];
    reg [7:0] r1 [0:1023];
    reg [7:0] r2 [0:1023];
    task xfer(input [7:0] tx, output [7:0] got);
        integer b;
        begin got = 0;
            for (b = 7; b >= 0; b = b - 1) begin
                #4 sclk = 0; si = tx[b];
                #4 got = {got[6:0], so}; sclk = 1;
            end
        end
    endtask
    task window(input [7:0] opc, input [7:0] arg, input integer n);
        integer k; reg [7:0] g;
        begin #50 csn = 0; #5;
            for (k = 0; k < n; k = k + 1) begin
                xfer(k == 0 ? opc : (k == 1 ? arg : 8'hFF), g); rx[k] = g;
            end
            #5 csn = 1;
        end
    endtask
    task window3(input [7:0] opc, input [7:0] hi, input [7:0] lo);
        reg [7:0] g;
        begin #50 csn = 0; #5; xfer(opc, g); xfer(hi, g); xfer(lo, g); #5 csn = 1; end
    endtask
    // read a 04/05 pair; samples are rx[3..1026]
    integer s0, s1, s2;
    reg [7:0] h4, h5;                                    // T21: byte 2 of each read
    task pair;
        integer i;
        begin
            s0 = drdy_falls; window(8'h04, 8'hFF, 1027); s1 = drdy_falls; h4 = rx[2];
            for (i = 0; i < 1024; i++) r1[i] = rx[i + 3];
            window(8'h05, 8'hFF, 1027); s2 = drdy_falls; h5 = rx[2];
            for (i = 0; i < 1024; i++) r2[i] = rx[i + 3];
        end
    endtask
    // seam = index of the largest circular step in r1; second = largest other
    integer seam, big, second;
    task find_seam;
        integer i, d;
        begin big = -1; seam = 0;
            for (i = 0; i < 1024; i++) begin
                d = r1[i] - r1[(i + 1023) % 1024]; if (d < 0) d = -d;
                if (d > big) begin big = d; seam = i; end
            end
            second = 0;
            for (i = 0; i < 1024; i++) if (i != seam) begin
                d = r1[i] - r1[(i + 1023) % 1024]; if (d < 0) d = -d;
                if (d > second) second = d;
            end
        end
    endtask
    // T2 on the held pair: one seam, crossing at 511/512; returns slope
    integer lvl, slope, nrise, nfall, maxstep;
    task check_record(input [8*24-1:0] tag);
        integer a, b, i, bad;
        begin
            find_seam;
            a = r1[(seam + 511) % 1024]; b = r1[(seam + 512) % 1024];
            if (second > maxstep) begin errors++; $display("FAIL %0s: second discontinuity %0d (seam %0d, step %0d)", tag, second, seam, big); end
            if (!((a < lvl) != (b < lvl))) begin errors++; $display("FAIL %0s: no crossing of %0d at 511/512 (%0d -> %0d, seam %0d)", tag, lvl, a, b, seam); end
            slope = b - a;
            if (slope > 0) nrise++; else nfall++;
            bad = 0; for (i = 0; i < 1024; i++) if (r2[i] !== ~r1[i]) bad++;
            if (bad) begin errors++; $display("FAIL %0s: CH2 != ~CH1 at %0d samples (refill during the pair?)", tag, bad); end
            if (s1 != s0 + 1 || s2 != s1) begin errors++; $display("FAIL %0s: strobes %0d/%0d per 04/05 (want 1/0)", tag, s1 - s0, s2 - s1); end
            $display("%0s: seam %0d (step %0d, next %0d), r[511..512] = %0d -> %0d (L %0d), strobes %0d+%0d",
                     tag, seam, big, second, a, b, lvl, s1 - s0, s2 - s1);
        end
    endtask
    // poll pairs every 1 ms until one strobes (max n)
    integer tries;
    task wait_strobed(input integer n);
        begin tries = 0;
            pair;
            while (s1 == s0 && tries < n) begin #1000000; pair; tries++; end
        end
    endtask

    // hold length: end of a strobing pair -> first sample written
    real tend, gap_ms;
    always @(posedge dut.we) if (tend > 0) begin gap_ms = ($realtime - tend) / 1e6; tend = 0; end
    initial begin tend = 0; gap_ms = -1; end
    integer k4, same, sl, good;
    // T14: every sample written, in order; the trigger's index; where the fill began
    reg [7:0] lg1 [0:1048575];
    reg [7:0] lg2 [0:1048575];
    reg [7:0] lf1 [0:1048575];                           // T15: the fractions
    reg [7:0] lf2 [0:1048575];
    integer nlog = 0, tix = 0, rix = 0;
    always @(posedge osc) if (dut.we) begin
        if (dut.pre == 0 && !dut.armed) rix = nlog;
        lg1[nlog] = dut.wdata; lg2[nlog] = dut.wdata2;
        lf1[nlog] = dut.wfr; lf2[nlog] = dut.wfr2; nlog = nlog + 1;
    end
    always @(posedge dut.hit) tix = nlog - 1;
    task pos_check(input integer n, input integer pk);
        integer i, bad, st, a, b;
        begin
            window3(8'h0B, n[15:8], n[7:0]);
            pair;
            if (s1 != s0) begin errors++; $display("FAIL T14 N=%0d: a record from before the change was handed over", n); end
            for (k4 = 0; k4 < 2; k4++) begin
                wait_strobed(60);
                if (s1 == s0) begin errors++; $display("FAIL T14 N=%0d: no record", n); end
                st = tix + n - 1024; bad = 0;
                for (i = 0; i < 1024; i++) if (r1[i] !== lg1[st + i] || r2[i] !== lg2[st + i]) bad++;
                if (bad || st < rix) begin errors++;
                    $display("FAIL T14 N=%0d: %0d samples wrong, record starts %0d after the fill began", n, bad, st - rix); end
                a = lg1[tix - 1]; b = lg1[tix];
                if (pk == 0 && !(a < lvl && b >= lvl)) begin errors++; $display("FAIL T14 N=%0d: not a crossing: %0d -> %0d", n, a, b); end
                if (pk == 1 && !(lg1[tix] === 60 && lg1[tix + 1] === 200)) begin errors++;
                    $display("FAIL T14 N=%0d: the trigger pair is %0d %0d", n, lg1[tix], lg1[tix + 1]); end
                if (n <= 1024 && (r1[1024 - n] !== lg1[tix])) begin errors++; $display("FAIL T14 N=%0d: trigger not at %0d", n, 1024 - n); end
                $display("T14 N=%0d%0s: trigger at index %0d, %0d fresh samples before it, record exact", n, pk ? " peak" : "", 1024 - n, tix - rix);
                #3000000;
            end
            window(8'h0E, 8'hFF, 40);
            if ({rx[24], rx[25]} !== n[15:0]) begin errors++; $display("FAIL T14 N=%0d reads back as %h%h", n, rx[24], rx[25]); end
        end
    endtask
    // T15: every ADC sample the capture takes, and an independent mean of them
    reg [7:0] sg1 [0:1048575];
    reg [7:0] sg2 [0:1048575];
    integer nsg = 0, nav = 0, badav = 0, avk = 1, avoff = 0, skip = 0, avon = 0;
    integer aw, q1, q2;
    always @(posedge osc) if (dut.s_en) begin sg1[nsg[19:0]] = adc2_d; sg2[nsg[19:0]] = adc_d; nsg = nsg + 1; end
    always @(posedge osc) if (dut.we) begin
        if (avon) begin
            if (skip > 0) skip = skip - 1;
            else begin
                q1 = 0; q2 = 0;
                for (aw = 0; aw < avk; aw = aw + 1) begin q1 = q1 + sg1[(nsg - avoff - avk + aw) & 20'hFFFFF]; q2 = q2 + sg2[(nsg - avoff - avk + aw) & 20'hFFFFF]; end
                nav = nav + 1;
                if (q1 * 256 / avk != {dut.wdata, dut.wfr} || q2 * 256 / avk != {dut.wdata2, dut.wfr2}) badav = badav + 1;
            end
        end
    end
    task avg_check(input [7:0] code, input integer k, input integer dec, input integer n, input [8*12-1:0] what);
        begin
            avon = 0; window(8'h01, code, 2);
            avk = k; avoff = dec - k + 1; skip = 2;      // the window opens the interval
            nav = 0; badav = 0; tries = 0; avon = 1;
            while (nav < n && tries < 500) begin #100000; tries++; end        // 50 ms at most
            avon = 0;
            if (nav < n) begin errors++; $display("FAIL T15 code %h %0s: only %0d samples", code, what, nav); end
            else if (badav) begin errors++; $display("FAIL T15 code %h %0s: %0d of %0d samples are not the mean of %0d", code, what, badav, nav, k); end
            else $display("T15 code %h %0s: %0d samples, each the mean of %0d ADC samples (ending %0d before the write)", code, what, nav, k, avoff);
        end
    endtask
    task avg_tests;
        begin
        // T15: averaging
        shape = 0; noisy = 1; window(8'h09, 8'h11, 2); #10000000; wait_strobed(30);
        #15000000;                                   // a plain record is now held
        window(8'h0A, 8'h06, 2); pair;
        if (s1 != s0) begin errors++; $display("FAIL T15 a record from before the switch was handed over"); end
        window(8'h0E, 8'hFF, 40);
        if (rx[26] !== 8'h86) begin errors++; $display("FAIL T15 0A reads back as %h", rx[26]); end
        for (k4 = 0; k4 < 3; k4++) begin
            #(10000000 + k4 * 450000); wait_strobed(30);
            if (s1 == s0) begin errors++; $display("FAIL T15 no record"); end
            #3000000; s0 = drdy_falls; window(8'h04, 8'hFF, 1027); s1 = drdy_falls;
            wait_strobed(30);                        // now a pair with the fractions inside it
            #12000000;
            s0 = drdy_falls; window(8'h04, 8'hFF, 1027); s1 = drdy_falls;
            for (sl = 0; sl < 1024; sl++) r1[sl] = rx[sl + 3];
            good = 0; same = 0;
            window(8'h14, 8'hFF, 1027); if (rx[2] !== 8'h14) errors++;
            for (sl = 0; sl < 1024; sl++) begin if (r1[sl] === lg1[tix - 512 + sl]) good++; if (rx[sl + 3] === lf1[tix - 512 + sl]) same++; end
            window(8'h15, 8'hFF, 1027);
            for (sl = 0; sl < 1024; sl++) if (rx[sl + 3] === lf2[tix - 512 + sl]) same++;
            window(8'h05, 8'hFF, 1027);
            for (sl = 0; sl < 1024; sl++) if (rx[sl + 3] === lg2[tix - 512 + sl]) good++;
            if (s1 != s0 + 1 || good != 2048 || same != 2048 || !(r1[511] < 128 && r1[512] >= 128)) begin errors++;
                $display("FAIL T15 readout: strobe %0d, %0d/2048 whole, %0d/2048 fractions, %0d -> %0d", s1 - s0, good, same, r1[511], r1[512]); end
            else $display("T15 readout: 2048 samples and fractions exact, rising at 511/512 (%0d -> %0d)", r1[511], r1[512]);
        end
        avg_check(8'h0D, 64, 100, 900, "noisy ramp");  avg_check(8'h0E, 128, 250, 300, "noisy ramp");
        avg_check(8'h0F, 256, 500, 120, "noisy ramp");  avg_check(8'h10, 512, 1000, 60, "noisy ramp");
        avg_check(8'h11, 2048, 2500, 20, "noisy ramp");  avg_check(8'h12, 4096, 5000, 10, "noisy ramp");
        shape = 3; avg_check(8'h12, 4096, 5000, 4, "full scale");
        if (dut.wdata !== 8'hFF || dut.wfr !== 8'h00 || dut.wdata2 !== 8'h00) begin errors++;
            $display("FAIL T15 full scale reads %h.%h / %h", dut.wdata, dut.wfr, dut.wdata2); end
        shape = 0; noisy = 0;
        window(8'h0A, 8'h02, 2); window(8'h01, 8'h0D, 2); #10000000; wait_strobed(30); #12000000;
        window(8'h04, 8'hFF, 1027); window(8'h14, 8'hFF, 1027);
        same = 0; for (sl = 0; sl < 1024; sl++) if (rx[sl + 3] === 8'h00) same++;
        window(8'h05, 8'hFF, 1027);
        if (same != 1024) begin errors++; $display("FAIL T15 off: %0d/1024 fractions are zero", same); end
        // T16: a held record, then another timebase
        #15000000; window(8'h01, 8'h0E, 2); pair;
        if (s1 != s0) begin errors++; $display("FAIL T16 a record from the old timebase was handed over"); end
        else $display("T16 timebase change: the held record is dropped");
        window(8'h01, 8'h0D, 2); window(8'h0A, 8'h00, 2); window(8'h09, 8'h00, 2); #10000000; wait_strobed(30);
        end
    endtask
    // T18: spacing between samples, in converter readings
    integer lastn = 0, gap = 0, badgap = 0, ngap = 0, wantgap = 0;
    always @(posedge osc) if (dut.we && wantgap != 0) begin
        if (ngap > 0 && nsg - lastn != wantgap) badgap = badgap + 1;
        lastn = nsg; ngap = ngap + 1;
    end
    task rate_check(input [7:0] code, input integer dec, input integer n);
        begin
            wantgap = 0; window(8'h01, code, 2); #1000; ngap = 0; badgap = 0; wantgap = dec; tries = 0;
            while (ngap < n && tries < 2000) begin #(dec * 100 + 4000); tries++; pair; end
            wantgap = 0;
            // a handover restarts the interval: at most one odd gap for each
            if (ngap < n || badgap > tries + 1) begin errors++; $display("FAIL T18 code %h: %0d samples, %0d not %0d apart", code, ngap, badgap, dec); end
            else $display("T18 code %h: %0d samples %0d readings apart", code, ngap, dec);
        end
    endtask
    task rate_tests;
        begin
        shape = 0; noisy = 1; window(8'h0A, 8'h00, 2);
        rate_check(8'h07, 1, 3000); rate_check(8'h09, 5, 3000); rate_check(8'h0A, 10, 2000); rate_check(8'h0B, 25, 1500);
        rate_check(8'h0C, 50, 1100); rate_check(8'h13, 10000, 6); rate_check(8'h14, 25000, 4);
        // a whole record at the fastest slow rate: a counter, exactly one reading per sample
        noisy = 0; counter_mode = 1; window(8'h0A, 8'h02, 2); window(8'h09, 8'h41, 2); window(8'h01, 8'h07, 2); #300000;
        wait_strobed(5); saw_check("T18 07", 1, 512);
        counter_mode = 0; noisy = 1; window(8'h0A, 8'h06, 2);
        avg_check(8'h0B, 16, 25, 900, "noisy ramp"); avg_check(8'h0C, 32, 50, 900, "noisy ramp");
        shape = 3; avg_check(8'h0B, 16, 25, 100, "full scale"); avg_check(8'h13, 4096, 10000, 3, "full scale"); shape = 0;
        noisy = 0; window(8'h0A, 8'h00, 2); window(8'h09, 8'h00, 2);
        end
    endtask
    // a time-ordered sawtooth record: +step everywhere, the rising crossing of 128 at index ti
    task saw_check(input [8*24-1:0] tag, input integer step, input integer ti);
        integer i, b1, b2;
        begin b1 = 0; b2 = 0;
            for (i = 1; i < 1024; i++) if (((r1[i] - r1[i-1]) & 8'hFF) != step) b1++;
            for (i = 0; i < 1024; i++) if (r2[i] !== ~r1[i]) b2++;
            if (b1 || b2 || s1 != s0 + 1 || s2 != s1 || (ti > 0 && !(r1[ti-1] < 128 && r1[ti] >= 128 && r1[ti] < 128 + step))) begin errors++;
                $display("FAIL %0s: %0d wrong steps, CH2 wrong at %0d, strobes %0d+%0d, %0d -> %0d", tag, b1, b2, s1 - s0, s2 - s1, ti > 0 ? r1[ti-1] : 0, r1[ti]); end
            else $display("%0s: 1024 samples %0d apart, %0d -> %0d at %0d", tag, step, ti > 0 ? r1[ti-1] : 0, r1[ti], ti);
        end
    endtask
    // T19: what the fast engine writes, and where its fill and its trigger fall
    reg [7:0] fl [0:1048575];
    integer nf = 0, frix = 0, ftix = 0;
    always @(posedge dut.u_fast.clk) begin
        if (!dut.u_fast.go) frix = nf;
        if (dut.u_fast.st) begin fl[nf[19:0]] = dut.u_fast.x1; nf = nf + 1; end
    end
    always @(posedge dut.u_fast.hit) ftix = nf - 6;                  // checked against the data below
    task fast_rec(input integer n, input integer step, input [8*24-1:0] tag);
        integer i, bad, st;
        begin
            wait_strobed(20);
            st = ftix + n - 1024; bad = 0;
            for (i = 0; i < 1024; i++) if (r1[i] !== fl[(st + i) & 20'hFFFFF]) bad++;
            if (s1 == s0 || bad || st < frix) begin errors++; $display("FAIL %0s N=%0d: strobe %0d, %0d samples wrong, starts %0d after the fill began", tag, n, s1 - s0, bad, st - frix); end
            if (!(fl[(ftix-1) & 20'hFFFFF] < 128 && fl[ftix & 20'hFFFFF] >= 128)) begin errors++; $display("FAIL %0s N=%0d: trigger on %0d -> %0d", tag, n, fl[(ftix-1) & 20'hFFFFF], fl[ftix & 20'hFFFFF]); end
            saw_check(tag, step, n < 1024 ? 1024 - n : 0);
        end
    endtask
    // T20: the converter clocks as they leave the chip. at: when the bus is read,
    // ns after adc_clk's last rise (slow engine).
    realtime eup = 0, per = 0, pmin = 1e9, pmax = 0, high = 0, at = 0, amin = 1e9, amax = 0;
    integer nenc = 0, nanti = 0;
    always @(posedge adc_clk) begin
        per = $realtime - eup; eup = $realtime; nenc = nenc + 1;
        if (per < pmin) pmin = per; if (per > pmax) pmax = per;
    end
    always @(negedge adc_clk) high = $realtime - eup;
    always @(adc_clk or ior1a) #0.1 if (adc_clk === ior1a) nanti = nanti + 1;
    always @(posedge osc) if (dut.s_en) begin
        at = $realtime - eup; if (at < amin) amin = at; if (at > amax) amax = at;
    end
    task enc_check(input integer ns);
        begin
            #20000; pmin = 1e9; pmax = 0; amin = 1e9; amax = 0; nenc = 0; nanti = 0; #200000;
            if (nenc < 200000 / ns - 2 || pmin < ns - 0.01 || pmax > ns + 0.01 || high < ns / 2 - 0.01 || high > ns / 2 + 0.01 || nanti) begin
                errors++; $display("FAIL T20 converter clock: %0d rises, %0.2f to %0.2f ns apart, high %0.2f, in phase %0d times", nenc, pmin, pmax, high, nanti); end
            else if (ns == 80 && (amin < 20 || amax > 60 || amax - amin > 0.01)) begin errors++; $display("FAIL T20 bus read %0.1f to %0.1f ns after the clock", amin, amax); end
            else $display("T20 converter clock: every %0d ns, antiphase%0s", ns, ns == 80 ? "" : " (125 MHz)");
        end
    endtask
    // T21. `early`: ask right after the last record was taken, not once armed
    task ask_check(input integer n, input integer early, input integer fst, input [8*16-1:0] tag);
        integer i, bad, st, ix, nx;
        begin
            window3(8'h0B, n[15:8], n[7:0]); pair; tries = 0;
            if (!early) begin
                if (fst) #400000; else #15000000;
                pair;
                if (s1 != s0) begin errors++; $display("FAIL T21 %0s N=%0d: a record nobody asked for", tag, n); end
            end
            window(8'h0C, 8'h01, 2);
            // the mark is for 04 and 05: any other read still echoes its own opcode
            wait (dut.full); #2000; window(8'h0E, 8'hFF, 10);
            if (rx[1] !== 8'hC3 || rx[2] !== 8'h0E) begin errors++; $display("FAIL T21 %0s N=%0d: 0E answers %h %h", tag, n, rx[1], rx[2]); end
            wait_strobed(40); bad = 0; nx = (n > 1024 && !fst) ? 1024 : n;
            ix = fst ? ftix : tix; st = ix + nx - 1024;
            for (i = 0; i < 1024; i++)
                if (fst ? r1[i] !== fl[(st + i) & 20'hFFFFF] : (r1[i] !== lg1[st + i] || r2[i] !== lg2[st + i])) bad++;
            if (s1 == s0 || s2 != s1 || bad || st < (fst ? frix : rix) || h4 !== 8'h84 || h5 !== 8'h85) begin errors++;
                $display("FAIL T21 %0s N=%0d early %0d: strobe %0d, %0d wrong, starts %0d after the fill began, marks %h %h", tag, n, early, s1 - s0, bad, st - (fst ? frix : rix), h4, h5); end
            else $display("T21 %0s N=%0d%0s: whole record, marked, %0d samples after the fill began", tag, n, early ? " early" : "", st - (fst ? frix : rix));
            // and the next one needs its own request
            if (fst) #400000; else #15000000;
            pair; if (s1 != s0) begin errors++; $display("FAIL T21 %0s N=%0d: the request outlived its record", tag, n); end
        end
    endtask
    task ask_tests(input integer fst);
        integer c;
        begin
        counter_mode = 0; noisy = 0; shape = 0;
        window(8'h06, 8'h00, 2); window(8'h09, 8'h41, 2); window(8'h0A, 8'h02, 2);
        window(8'h01, fst ? 8'h04 : 8'h0D, 2); window(8'h08, 8'hF0, 2); #20000;
        for (c = 0; c < 2; c++) begin
            ask_check(512, c, fst, "plain"); ask_check(16, c, fst, "plain"); ask_check(1008, c, fst, "plain");
            ask_check(1024, c, fst, "plain"); ask_check(3000, c, fst, "plain");
        end
        if (fst) begin
            window(8'h01, 8'h05, 2); ask_check(512, 0, 1, "62.5 MS/s"); window(8'h01, 8'h06, 2); ask_check(512, 1, 1, "25 MS/s");
            window(8'h01, 8'h08, 2); ask_check(512, 0, 1, "5 MS/s");
        end else begin
            // a pulse narrower than a sample, below the level: the pairs must stay min, max
            shape = 1; window(8'h0A, 8'h03, 2); ask_check(664, 0, 0, "peak"); ask_check(512, 1, 0, "peak");
            good = 0; window3(8'h0B, 8'h02, 8'h00); pair; window(8'h0C, 8'h01, 2); wait_strobed(40);
            for (sl = 0; sl < 1024; sl = sl + 2) if (r1[sl] === 60 && (r1[sl+1] === 60 || r1[sl+1] === 200)) good++;
            if (good != 512) begin errors++; $display("FAIL T21 peak: %0d/512 pairs are min, max", good); end
            shape = 0; window(8'h0A, 8'h06, 2); ask_check(512, 0, 0, "average");
            window(8'h0A, 8'h02, 2); window(8'h01, 8'h07, 2); ask_check(512, 1, 0, "12.5 MS/s"); window(8'h01, 8'h0D, 2);
        end
        // a trigger first, then the request: not marked, its own N, nothing carried over
        noisy = 0; window3(8'h0B, 8'h02, 8'h00); counter_mode = fst; window(8'h08, 8'h80, 2); pair;
        wait (fst ? dut.u_fast.hit : dut.hit); window(8'h0C, 8'h01, 2); wait_strobed(40);
        if (s1 == s0 || h4 !== 8'h04 || h5 !== 8'h05 || !(r1[511] < 128 && r1[512] >= 128)) begin errors++;
            $display("FAIL T21 trigger then request: strobe %0d, marks %h %h, %0d -> %0d", s1 - s0, h4, h5, r1[511], r1[512]); end
        if (fst) #100000; else #15000000;            // now one is held: ask, read, move the level off
        window(8'h0C, 8'h01, 2);
        if (!fst) begin
            pair; if (s1 == s0 || h4 !== 8'h04) begin errors++; $display("FAIL T21 held record: strobe %0d, mark %h", s1 - s0, h4); end
        end
        window(8'h08, 8'hF0, 2); counter_mode = 0; #400000; pair; pair;
        if (fst) #400000; else #15000000;
        pair; if (s1 != s0) begin errors++; $display("FAIL T21 a request survived the record it was for"); end
        // a request dropped with the fill it was made in
        window(8'h0C, 8'h01, 2); window3(8'h0B, 8'h02, 8'h00); if (fst) #400000; else #15000000;
        pair; if (s1 != s0) begin errors++; $display("FAIL T21 a request survived a new fill"); end
        else $display("T21 %0s: a trigger wins over a request, requests do not carry over", fst ? "fast" : "slow");
        window(8'h08, 8'h80, 2); lvl = 128; window(8'h0A, 8'h00, 2); window(8'h09, 8'h00, 2);
        #10000000; wait_strobed(30); if (!fst) begin #15000000; wait_strobed(30); end
        end
    endtask
    task fast_tests;
        integer c, st;
        begin
        enc_check(80);
        noisy = 0; counter_mode = 1; window(8'h08, 8'h80, 2); window(8'h0A, 8'h02, 2); window(8'h09, 8'h41, 2); window(8'h06, 8'h00, 2);
        window(8'h01, 8'h04, 2); enc_check(8); window(8'h01, 8'h07, 2); enc_check(80);
        window3(8'h0B, 8'h02, 8'h00);
        for (c = 0; c <= 8; c++) if (c != 7) begin
            st = c == 8 ? 25 : c == 6 ? 5 : c == 5 ? 2 : 1;
            #100000; window(8'h01, c[7:0], 2); pair;
            if (s1 != s0) begin errors++; $display("FAIL T19 code %0d: a record from the old timebase was handed over", c); end
            window(8'h0E, 8'hFF, 40); if (rx[29] !== {1'b1, rx[29][6:4], 4'hB}) begin errors++; $display("FAIL T19 diag %h", rx[29]); end
            for (k4 = 0; k4 < 3; k4++) begin #(250000 + k4 * 777); fast_rec(512, st, "T19 fast"); end
        end
        window(8'h01, 8'h04, 2);
        // both capture edges give a good record in this model
        window(8'h0F, 8'h00, 2); #3000; wait_strobed(5); fast_rec(512, 1, "T19 rising edge"); window(8'h0F, 8'h03, 2); #3000; wait_strobed(5);
        window3(8'h0B, 8'h00, 8'h10); fast_rec(16, 1, "T19 pos"); window3(8'h0B, 8'h00, 8'hB0); fast_rec(176, 1, "T19 pos");
        window3(8'h0B, 8'h03, 8'hF0); fast_rec(1008, 1, "T19 pos"); window3(8'h0B, 8'h04, 8'h00); fast_rec(1024, 1, "T19 pos");
        window3(8'h0B, 8'h04, 8'h02); fast_rec(1026, 1, "T19 pos"); window3(8'h0B, 8'h0B, 8'hB8); fast_rec(3000, 1, "T19 pos");
        window3(8'h0B, 8'hFF, 8'hFE); fast_rec(65534, 1, "T19 pos");
        window3(8'h0B, 8'h02, 8'h00); fast_rec(512, 1, "T19 pos");
        // CH2 = ~CH1: CH2 rises only at CH1's wrap, 255 -> 0
        window(8'h06, 8'h01, 2); #20000; wait_strobed(5);
        if (s1 == s0 || !(r2[511] < 128 && r2[512] >= 128)) begin errors++; $display("FAIL T19 CH2 source: %0d -> %0d", r2[511], r2[512]); end
        else $display("T19 CH2 source: CH2 %0d -> %0d at 512", r2[511], r2[512]);
        // falling on CH1 = the wrap
        window(8'h06, 8'h00, 2); window(8'h09, 8'h42, 2); #20000; wait_strobed(5); #20000; wait_strobed(5);
        if (s1 == s0 || r1[511] !== 255 || r1[512] !== 0) begin errors++; $display("FAIL T19 falling: %0d -> %0d", r1[511], r1[512]); end
        else $display("T19 falling: 255 -> 0 at 512");
        // hysteresis: the signal dips to 127, the level is 130. 4 counts of it
        // must never fire, 1 count must (the same signal, so it is not just dead)
        counter_mode = 0; shape = 4; window(8'h09, 8'h41, 2); window(8'h08, 8'd130, 2); #20000; pair; #400000; pair; #400000; pair;
        if (s1 != s0) begin errors++; $display("FAIL T19 hysteresis: 4 counts fired on a 3-count dip"); end
        window(8'h09, 8'h11, 2); wait_strobed(5);
        if (s1 == s0) begin errors++; $display("FAIL T19 hysteresis: 1 count did not fire"); end
        else $display("T19 hysteresis: 4 counts silent, 1 count fires, on the same signal");
        shape = 0; counter_mode = 1; window(8'h09, 8'h41, 2);
        // a level change drops the record that is held
        window(8'h08, 8'h80, 2); #100000; window(8'h08, 8'h90, 2); pair;
        if (s1 != s0) begin errors++; $display("FAIL T19 a record from the old level was handed over"); end
        // noise: a triangle, edge choice must hold
        counter_mode = 0; noisy = 1; shape = 0; window(8'h08, 8'h80, 2); window(8'h01, 8'h08, 2); lvl = 128;
        for (k4 = 0; k4 < 6; k4++) begin
            window(8'h09, k4 < 3 ? 8'h41 : 8'h42, 2); #(1200000 + k4 * 37000); wait_strobed(20);
            sl = r1[552] - r1[472];
            if (s1 == s0 || (sl > 0) != (k4 < 3) || (r1[511] < 128) == (r1[512] < 128)) begin errors++; $display("FAIL T19 noisy %0d: slope %0d", k4, sl); end
        end
        $display("T19 noisy ramp at 5 MS/s: edge choice checked 3+3 times");
        // and back to the slow engine, which kept running on the wrong converter clock
        noisy = 0; window(8'h01, 8'h0D, 2); pair;
        if (s1 != s0) begin errors++; $display("FAIL T19 back to 0D: a stale record was handed over"); end
        window(8'h0A, 8'h00, 2); window(8'h09, 8'h00, 2); #10000000; wait_strobed(30); maxstep = 2; check_record("T19 back at 0D");
        end
    endtask
    task fine_check(input [7:0] c, input [3:0] f, input integer rising, input integer two);
        integer i, a, b, l, bad; reg [7:0] wa, wb;
        begin bad = 0; l = two ? c * 16 : c * 16 + f;
            window(8'h09, rising ? 8'h41 : 8'h42, 2);
            if (two) begin window3(8'h08, c, 8'hB0); window(8'h08, c, 2); end
            else window3(8'h08, c, {f, 4'h5});               // the low nibble is not looked at
            window(8'h0E, 8'hFF, 40);
            if (rx[27] !== c || rx[28] !== (two ? 8'h00 : {f, 4'h0})) begin errors++; $display("FAIL T17 level reads back %h %h", rx[27], rx[28]); end
            #10000000; wait_strobed(30);                     // flush
            for (i = 0; i < 4; i++) begin
                #(12000000 + i * 450000);
                s0 = drdy_falls; window(8'h04, 8'hFF, 1027); s1 = drdy_falls; wa = rx[514]; wb = rx[515];
                window(8'h14, 8'hFF, 1027); a = wa * 16 + rx[514][7:4]; b = wb * 16 + rx[515][7:4];
                window(8'h05, 8'hFF, 1027);
                if (s1 != s0 + 1 || (rising ? !(a < l && b >= l) : !(a >= l && b < l))) begin bad++;
                    if (bad == 1) $display("FAIL T17 level %0d/16, %0s: strobe %0d, %0d -> %0d", l, rising ? "rising" : "falling", s1 - s0, a, b); end
            end
            if (bad) errors++;
            else $display("T17 level %0d + %0d/16 %0s: 4/4 records cross it at 511/512 (last %0d -> %0d sixteenths)", c, two ? 0 : f, rising ? "rising" : "falling", a, b);
        end
    endtask
    task fine_tests;
        begin
        shape = 4; window(8'h01, 8'h0D, 2); window(8'h0A, 8'h06, 2);
        fine_check(128, 5, 1, 0); fine_check(128, 5, 0, 0); fine_check(128, 11, 1, 0); fine_check(128, 11, 0, 0);
        fine_check(129, 1, 1, 0); fine_check(128, 0, 1, 1); fine_check(129, 0, 0, 1);
        // plain samples: above 128 + 8/16 means 129 and up
        shape = 0; window(8'h0A, 8'h02, 2); window(8'h09, 8'h41, 2); window3(8'h08, 8'h80, 8'h80);
        #10000000; wait_strobed(30); #12000000; wait_strobed(30);
        if (s1 == s0 || !(r1[511] < 129 && r1[512] >= 129)) begin errors++; $display("FAIL T17 plain: %0d -> %0d", r1[511], r1[512]); end
        else $display("T17 plain samples, level 128 + 8/16: %0d -> %0d", r1[511], r1[512]);
        window(8'h08, 8'h80, 2); window(8'h0A, 8'h00, 2); window(8'h09, 8'h00, 2); #10000000; wait_strobed(30);
        end
    endtask
    // T8/T9: n records at stepped phases; every CH1 slope over +/-40 must be `want`
    task edge_run(input integer n, input integer want, input [8*24-1:0] tag);
        integer i, good;
        begin good = 0;
            for (i = 0; i < n; i++) begin
                #(10000000 + i * 450000); wait_strobed(30);
                if (s1 == s0) begin errors++; $display("FAIL %0s: no record", tag); end
                else begin
                    check_record(tag);
                    sl = r1[(seam + 552) % 1024] - r1[(seam + 472) % 1024];
                    if ((sl > 0) == (want > 0)) good++;
                end
            end
            if (good != n) begin errors++; $display("FAIL %0s: %0d/%0d on the chosen edge", tag, good, n); end
            else $display("%0s: %0d/%0d on the chosen edge", tag, good, n);
        end
    endtask
    initial begin
        nrise = 0; nfall = 0; maxstep = 2;    // 0x0D: ~1.6 counts/sample
        // the firmware's boot sequence; 08 AD -> L = 173 (M65b: raw, no -28)
        window(8'h01, 8'h0D, 2);
        window(8'h02, 8'h03, 2); window(8'h06, 8'h00, 2);
        window(8'h07, 8'h00, 2); window(8'h08, 8'hAD, 2);
        lvl = 173;
        window(8'h0E, 8'hFF, 10);
        if (rx[8][4] !== 1'b0) begin errors++; $display("FAIL hold is on at boot"); end
`ifdef SWITCH_BENCH
        if ($test$plusargs("identity")) begin
            repeat (2) begin
                window(8'h0E, 8'hFF, 576);
                if (rx[1] !== 8'hC3 || rx[2] !== 8'h0E || rx[3] !== 8'hA5 ||
                    rx[30] !== `SWITCH_BENCH || rx[31] !== 1) errors++;
                for (sl = 64; sl < 576; sl++)
                    if (rx[sl] !== ((`SWITCH_BENCH == 2) ? sl[7:0] ^ {7'd0, sl[8]} : 8'h80))
                        errors++;
            end
            if (errors == 0) $display("PASS: role, version and diagnostic tail");
            else $display("FAIL: %0d errors", errors);
            $finish;
        end
`endif
        if ($test$plusargs("fastonly")) begin        // quick look at T18/T19
            window(8'h08, 8'h80, 2); lvl = 128; #10000000; wait_strobed(30); rate_tests; fast_tests; ask_tests(1);
            if (errors == 0) $display("PASS: every slow rate, the fast engine"); else $display("FAILED: %0d errors", errors);
            $finish;
        end
        window(8'h0D, 8'h10, 2);                     // hold on for T1-T6
        if ($test$plusargs("askonly")) begin         // quick look at T21
            window(8'h0D, 8'h00, 2); window(8'h08, 8'h80, 2); lvl = 128; #10000000; wait_strobed(30);
            ask_tests(!$test$plusargs("nofast"));
            if (errors == 0) $display("PASS: requests"); else $display("FAILED: %0d errors", errors);
            $finish;
        end
        if ($test$plusargs("avgonly")) begin         // quick look at T15/T16; lvl as the full run leaves it
            window(8'h0D, 8'h00, 2); window(8'h08, 8'h80, 2); lvl = 128;
            window(8'h0A, 8'h02, 2); window(8'h09, 8'h41, 2); #10000000; wait_strobed(30);
            avg_tests; fine_tests;
            if (errors == 0) $display("PASS: averaging"); else $display("FAILED: %0d errors", errors);
            $finish;
        end
        // T1: first fill (needs 512 pre + 512 post at 125 kS/s ~ 8.2 ms)
        #100000; s0 = drdy_falls; window(8'h04, 8'hFF, 1027);
        if (drdy_falls != s0) begin errors++; $display("FAIL T1 strobe during the first fill"); end
        wait_strobed(30);
        if (s1 == s0) begin errors++; $display("FAIL T1 no strobe after %0d ms", tries); end
        else begin
            check_record("T2/T3 first record");
            // T4: refilling -> a 04 read does not strobe
            tend = $realtime;
            s0 = drdy_falls; window(8'h04, 8'hFF, 1027);
            if (drdy_falls != s0) begin errors++; $display("FAIL T4 strobe right after a pair"); end
            same = 0; for (k4 = 0; k4 < 1024; k4++) if (rx[k4 + 3] === r1[k4]) same++;
            if (same != 1024) begin errors++; $display("FAIL T4 record not frozen in the hold: %0d/1024 same", same); end
            wait (tend == 0); #1;
            $display("T4 hold: first new sample %0.3f ms after the pair (HOLD = %0.3f ms)", gap_ms, HOLD * 40e-6);
            if (gap_ms < HOLD * 40e-6 || gap_ms > HOLD * 40e-6 + 0.02) begin errors++; $display("FAIL T4 hold length"); end
            if ($test$plusargs("holdonly")) begin
                if (errors == 0) $display("PASS: hold length"); else $display("FAILED: %0d errors", errors);
                $finish;
            end
        end
        // more records: crossing stays at 512; collect slopes (T6)
        // the read time sets the next cycle's phase, so step it by ~1/4 triangle
        // period: at a fixed cadence the cycle locks to one edge (M65d's beat)
        for (k4 = 0; k4 < 6; k4++) begin
            #(15000000 + k4 * 450000); wait_strobed(30);
            if (s1 == s0) begin errors++; $display("FAIL no strobe in a later record"); end
            else check_record("record");
        end
        if (nrise == 0 || nfall == 0) begin errors++; $display("FAIL T6 both edges: %0d rising, %0d falling", nrise, nfall); end
        // T4b: hold off, then on again
        window(8'h0D, 8'h00, 2); #3000000; wait_strobed(30);
        tend = $realtime; gap_ms = -1; #100000;
        if (gap_ms < 0 || gap_ms > 0.02) begin errors++; $display("FAIL T4b hold off: gap %0.3f ms", gap_ms); end
        else $display("T4b hold off (0D 00): first new sample after %0.4f ms", gap_ms);
        wait_strobed(30); if (s1 == s0) begin errors++; $display("FAIL T4b no record"); end else check_record("T4b record");
        window(8'h0D, 8'h10, 2); #3000000; wait_strobed(30);
        tend = $realtime; gap_ms = -1; #100000;
        if (gap_ms >= 0) begin errors++; $display("FAIL T4b hold did not come back"); end
        tend = 0;
        // T4c: diagnostics (op 0E): marker, mode/hold-off bits, osc count, tail
        window(8'h0D, 8'h10, 2); window(8'h0E, 8'hFF, 40);
        if (rx[3] !== 8'hA5 || rx[8][4:0] !== 5'h10 || {rx[22], rx[23]} !== 16'd16 ||
            rx[13][5:0] === 6'd0 || {rx[24], rx[25]} !== 16'd512 || rx[26] !== 8'h80 || rx[39] !== 8'h80) begin
            errors++; $display("FAIL T4c diag: %h %h %h%h %h %h", rx[3], rx[8], rx[22], rx[23], rx[13], rx[24]); end
        else $display("T4c diagnostics ok (status %h, osc count %0d)", rx[8], {rx[22], rx[23]});
        window(8'h0D, 8'h00, 2); window(8'h0E, 8'hFF, 40);
        if (rx[3] !== 8'hA5 || rx[8][4:0] !== 5'h00) begin errors++; $display("FAIL T4c diag after 0D 00: %h", rx[8]); end
        // T5: level above the signal (0xF0 -> L 240 > 215): no strobe in 30 ms
        window(8'h08, 8'hF0, 2);
        #2000000; pair;                              // may hand over one already held
        #30000000; pair;
        if (s1 != s0 || s2 != s1) begin errors++; $display("FAIL T5 strobed with the level above the signal"); end
        else $display("T5 level above the signal: no strobe in 30 ms");
        window(8'h08, 8'h80, 2); lvl = 128;          // back inside
        wait_strobed(30);
        if (s1 == s0) begin errors++; $display("FAIL T5 no strobe after the level came back"); end
        else check_record("T5 resumed");
        // T8: edge select, noisy ramp; the level stays at 128
        noisy = 1; maxstep = 7;
        window(8'h09, 8'h41, 2); #10000000; wait_strobed(30); edge_run(5,  1, "T8 rising");
        window(8'h09, 8'h42, 2); #10000000; wait_strobed(30); edge_run(5, -1, "T8 falling");
        // T9: CH2 source, rising -> CH1 falls through 127/128
        window(8'h06, 8'h01, 2); window(8'h09, 8'h41, 2); #10000000; wait_strobed(30);
        edge_run(4, -1, "T9 CH2 rising");
        window(8'h06, 8'h00, 2); window(8'h09, 8'h00, 2); #10000000; wait_strobed(30);
        noisy = 0;
        // T10: time order
        window(8'h0A, 8'h02, 2); #10000000; wait_strobed(30);
        for (k4 = 0; k4 < 3; k4++) begin
            #(10000000 + k4 * 450000); wait_strobed(30); check_record("T10 ordered");
            if (seam != 0) begin errors++; $display("FAIL T10 seam at %0d, not 0", seam); end
        end
        // T11: glitch, first without peak detect (must miss it), then with
        shape = 1; window(8'h09, 8'h41, 2); #20000000; pair; #30000000; pair;
        if (s1 != s0) begin errors++; $display("FAIL T11 the glitch fired without peak detect"); end
        else $display("T11 one-sample glitch, peak detect off: no trigger in 30 ms");
        window(8'h0A, 8'h03, 2); wait_strobed(30);
        for (k4 = 0; k4 < 3; k4++) begin
            #(10000000 + k4 * 450000); wait_strobed(30);
            if (s1 == s0) begin errors++; $display("FAIL T11 no trigger with peak detect"); end
            good = 0; same = 0;
            for (sl = 0; sl < 1024; sl = sl + 2) begin
                if (r1[sl] === 60 && r1[sl+1] === 200 && r2[sl] === 55 && r2[sl+1] === 195) good++;
                if (r1[sl] === 60 && r1[sl+1] === 60 && r2[sl] === 195 && r2[sl+1] === 195) same++;
            end
            $display("T11 peak detect: %0d glitch pairs, %0d flat, r[512..513] = %0d %0d", good, same, r1[512], r1[513]);
            if (good < 5 || good > 6 || good + same != 512 || r1[512] !== 60 || r1[513] !== 200) begin
                errors++; $display("FAIL T11 record"); end
        end
        // T12: square, 125 Hz-ish; each edge choice must give that edge
        shape = 2;
        for (k4 = 0; k4 < 8; k4++) begin
            window(8'h09, k4 < 4 ? 8'h41 : 8'h42, 2); #10000000; wait_strobed(30);
            #(10000000 + k4 * 230000); wait_strobed(30);
            if (s1 == s0 || (r1[508] < 128) != (k4 < 4) || (r1[518] >= 128) != (k4 < 4)) begin
                errors++; $display("FAIL T12 %0s: %0d -> %0d", k4 < 4 ? "rising" : "falling", r1[508], r1[518]); end
        end
        $display("T12 square in peak detect: edge choice checked 4+4 times");
        // T13: switching format drops the record already held in the old one
        shape = 0; window(8'h0A, 8'h02, 2); window(8'h09, 8'h00, 2); #10000000; wait_strobed(30);
        #15000000;                                   // a normal record is now held
        window(8'h0A, 8'h03, 2); pair;
        if (s1 != s0) begin errors++; $display("FAIL T13 a record from before the switch was handed over"); end
        wait_strobed(30); good = 0;
        for (sl = 0; sl < 1024; sl = sl + 2) if (r1[sl] <= r1[sl+1] && r2[sl] <= r2[sl+1]) good++;
        if (s1 == s0 || good != 512) begin errors++; $display("FAIL T13 %0d/512 pairs are min,max", good); end
        else $display("T13 format switch: old record dropped, next one 512/512 min,max pairs");
        shape = 0; window(8'h0A, 8'h00, 2); window(8'h09, 8'h00, 2); #10000000; wait_strobed(30);
        // T14: position
        window(8'h0A, 8'h02, 2); window(8'h09, 8'h41, 2); #10000000; wait_strobed(30);
        #15000000;                                   // a record is now held: the first change must drop it
        pos_check(664, 0); pos_check(16, 0); pos_check(1008, 0); pos_check(1024, 0); pos_check(3000, 0);
        shape = 1; window(8'h0A, 8'h03, 2);
        pos_check(664, 1); pos_check(1500, 1);
        shape = 0; window(8'h0A, 8'h00, 2); window(8'h09, 8'h00, 2); window3(8'h0B, 8'h02, 8'h00);
        #10000000; wait_strobed(30);
        avg_tests; fine_tests; window(8'h01, 8'h0D, 2); ask_tests(0);
        if (!$test$plusargs("nofast")) begin rate_tests; fast_tests; ask_tests(1); end   // build.sh runs these with +fastonly
        // timebase 0x0F (25 kS/s, /500): one record ~41 ms
        window(8'h01, 8'h0F, 2); maxstep = 8;      // 0x0F: ~7.8 counts/sample
        #45000000; wait_strobed(90);                 // flush one begun at 0x0D
        #45000000; wait_strobed(90);
        if (s1 == s0) begin errors++; $display("FAIL no strobe at 0x0F"); end
        else check_record("0x0F record");
        window3(8'h0B, 8'h0B, 8'hB8);                // 3000, which raw mode must ignore
        // T7: raw mode, counter data ("0D 08"): linear, +1 per 2
        window(8'h01, 8'h0D, 2);
        counter_mode = 1;
        window(8'h0D, 8'h08, 2);
        #200000; pair; #200000; pair; #200000; pair;
        begin : t7
            integer i, ch, bd;
            ch = 0; bd = 0;
            for (i = 1; i < 1024; i++) if (r1[i] !== r1[i-1]) begin
                ch++; if (((r1[i] - r1[i-1]) & 8'hFF) != 1) bd++; end
            $display("T7 raw: %0d value changes (expect ~512), %0d not +1, strobes %0d+%0d", ch, bd, s1 - s0, s2 - s1);
            if (bd || ch < 505 || ch > 515 || s1 != s0 + 1) begin errors++; $display("FAIL T7 raw record"); end
        end
        $display("edges seen: %0d rising, %0d falling", nrise, nfall);
        if (errors == 0) $display("PASS: cap3_top (trigger at 512 after the pointer, one seam, either edge, 1 strobe/pair, pair from one record, edge select with noise, CH2 source, time order, peak detect, trigger position, averaging, level between counts, optional hold, hold above level, resume, 0x0D/0x0F, raw linear)");
        else $display("FAILED: %0d errors", errors);
        $finish;
    end
endmodule
