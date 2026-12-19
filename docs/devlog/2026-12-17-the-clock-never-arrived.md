# The clock never arrived

*2026-12-16 to 2026-12-17, bench unit #1. FPGA stage S1, branch `fpga-hello`.*

> **Correction, later the same day:** the diagnosis below is wrong. The flops
> were held in reset by an untied GSR input, not starved of a clock, and
> diag3/diag4 never tested the right wire. With GSR tied (and counters built
> without carry chains) the open-toolchain hello passes. See
> [The reset was always on](2026-12-17-the-reset-was-always-on.md).

Until now, every bitstream this project has loaded into the FPGA was FNIRSI's
own scope image, lifted out of the stock firmware. The long-term plan needs
our own FPGA designs, and stage S1 is the smallest possible test of that: a
"hello world" image. It answers one question. Can our firmware load a design
we wrote, and does that design run?

It can, and it does. But not yet with the toolchain we meant to use.

## The image

The design uses only the four pins the MCU already talks to the FPGA on
(SCLK, MISO, CS, MOSI). With CS low, 64 clocks read back `48454C4F` ("HELO")
followed by a frame counter that goes up by one each read. With CS high, MISO
is just MOSI inverted. There's no PLL, no RAM and no ADC: nothing that could
fail for a reason other than "the load path doesn't work".

It's built with the open toolchain (yosys, nextpnr, apicula, with the GW1N-2
patches from our FPGA work) and packed to the same 722-frame shape as stock's
bitstream. It's loaded by the same bit-bang loader that has brought up the
stock image cold since August. `make guest-hello` on the branch; the bench
checklist is [`docs/fpga_hello_world_bench.md`](https://github.com/DavidClawson/OpenScope-2C53T/blob/fpga-hello/docs/fpga_hello_world_bench.md)
on the same branch.

## First load: accepted, then nothing

Before a true power cycle the config port stayed shut (`CFG:00000000 D0`).
That's expected: a configured FPGA ignores new configuration until it loses
power. After POWER → "Goodbye" → unplug → replug, the overlay read
`CFG:0003F460 D1`. That's DONE set, the same status word stock's image gives,
and the first time this chip has accepted a bitstream that FNIRSI didn't
build.

Then every frame read `0000000000000000`.

Driving the pins by hand over the USB shell (`fpga busrelease`, then `gpio`)
split it in two. With CS high the FPGA was a perfect inverter, so the
combinational logic and the pins worked. With CS low, nothing moved through 16
slow clock cycles. Something about the flip-flops was wrong.

## Narrowing it down

Each step was a small diagnostic design, flashed and probed by hand:

| image | what it tests | result |
|---|---|---|
| diag | flops toggled by SCLK, and by MOSI | the SCLK pin reaches the logic (4/4); **0/8 and 0/8 toggles** |
| diag2 | two flops, async preset/clear from MOSI, loaded on an SCLK edge | frozen at their power-up values |
| diag3 | diag2 + the global set/reset input tied the way stock ties it | no change |
| diag4 | diag2 + stock's four chip-wide config tiles copied in bit for bit | no change |

Two theories died along the way. The first, from reading the bitstream back,
was that the flops had been packed as latches. That turned out to be our
**unpacker** misreading one ambiguous bit; the packed bits were right. The
second was the global set/reset line, which diag3 and diag4 ruled out
between them.

## The positive control

Gowin's own tools (the free Education edition) can build for the GW1N-1P5C,
and bitstreams built for it carry our chip's exact IDCODE, `0x0120681B`. The
vendor's pin report also puts our four pins at the same numbers we use. So
the vendor tools can build a design that our loader can put on this board.

That gives a positive control: the same Verilog, built by the vendor instead.

- **diag2, vendor-built: 6/6 checks pass.** Preset, clear and the clock edge
  all do what the design says, every round.
- **hello, vendor-built: `HI:OK S:48454C4F D:+1 LB:4/4`, 3/3 runs**, with
  frames `48454C4F00000007`, `…08`, `…09`: "HELO" and a counter advancing
  each read.

**That's S1: our firmware loads a design that isn't stock's, and it runs on
the FPGA.** The loader, the stock-shaped packing and the pin map are all
proven. What remains is the toolchain.

## What the open toolchain gets wrong

Same design, same pins, same chip, same loader, so the difference has to be
in the bits. Comparing the two builds:

- The flip-flop configuration matches. For the same design, both builds set
  the same slice attributes, and every set bit in both builds (and in stock's)
  maps to a known fuse. No hidden vendor-only bits.
- **The clock path differs.** The vendor puts SCLK on the FPGA's global clock
  network. Stock's image clocks every flip-flop from that network too.
  nextpnr can't yet route a pad clock onto the global network for this chip,
  so we had told it to carry the clock over ordinary local wiring instead.
  No working bitstream we have does that, and on silicon those flops never
  see an edge.

So the next job is in the toolchain: route clocks onto the global network the
way the vendor does. The vendor build shows exactly how, and the vendor tools
can generate as many reference bitstreams as we need. The A/B pair stays in
the branch (`make guest-diag2` vs `make guest-vdiag2`, probed with
`scripts/fpga_probe_diag2.py`) so the fix can be tested the moment it exists.

## A retraction

Mid-session, diag2's result was summarised as "the async preset and clear are
ignored too". That claim wasn't earned. On this FPGA family a flip-flop's
power-up value is the same as its preset or clear value. So preset and clear
can only show a change after a clock edge has loaded the opposite value. With
the clock dead, diag2 never tested them. What's proven is the clock, and only
the clock.

## Why this stays on a branch

None of this changes the firmware on `main`. The hello images replace the
scope bitstream, so they are bench-only builds. The work lives on the
`fpga-hello` branch until the open toolchain produces images that clock.
