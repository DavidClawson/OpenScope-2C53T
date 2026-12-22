// sim_rpll.v — behavioural stand-in for the GW1N-2 rPLL, simulation only.
// Fixed, distinct output rates so the testbench can check that each counter
// is wired to the output it claims: CLKOUT 100 MHz, CLKOUTP 100 MHz (90 deg),
// CLKOUTD 125 MHz (the fast engine's), CLKOUTD3 62.5 MHz (measured); LOCK rises 2 us after start.
`timescale 1ns/1ps
module rPLL #(
    parameter FCLKIN = "25.0", parameter IDIV_SEL = 0, parameter FBDIV_SEL = 1,
    parameter ODIV_SEL = 8
) (
    output reg CLKOUT = 0, output reg CLKOUTP = 0, output reg CLKOUTD = 0,
    output reg CLKOUTD3 = 0, output reg LOCK = 0,
    input CLKIN, input CLKFB, input [5:0] FBDSEL, input [5:0] IDSEL,
    input [5:0] ODSEL, input [3:0] DUTYDA, input [3:0] PSDA, input [3:0] FDLY,
    input RESET, input RESET_P
);
    always #5 CLKOUT = ~CLKOUT;
    initial begin #2.5; forever #5 CLKOUTP = ~CLKOUTP; end
    always #8 CLKOUTD3 = ~CLKOUTD3;
    // +nofast: stopped, for runs that never use the fast engine (it is most of
    // the simulation's work)
    initial if (!$test$plusargs("nofast")) forever #4 CLKOUTD = ~CLKOUTD;
    initial #2000 LOCK = 1;
endmodule
