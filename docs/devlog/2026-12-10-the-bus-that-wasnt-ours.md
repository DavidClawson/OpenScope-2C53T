# The bus that wasn't ours

**2026-12-10** · FPGA bitstream RE · third entry, two unrelated threads that crossed

This week produced one bit-exact triumph and one beautiful nothing. The triumph
closed the toolchain story started in [One tile down](2026-12-10-one-tile-down.md);
the nothing dissolved a ghost that three of our own documents had been chasing.

## Act I: the toolchain learned to speak PLL — and the numbers finally closed

With the config surface located (tile (1,0), the zero-bel neighbour holding the
device file's native 1351-row attribute table), the next question was whether we
could *write* one. Two days later: yes, end to end.

The packer gained a raw-inject path (`RAW_<ATTR>=<value>` params, unknown names
raise loudly — the M39 silent-no-write trap closed by design), validated by
three gates: **A**, repacking the decoded stock configuration reproduced all
103 attribute bits with zero missing and zero extra; **B**, editing two fields
moved exactly three bits, inside their own encoding bands; **C**, the legacy
path was untouched. Then nextpnr itself got rebuilt — the June binary's boost
1.83 soname had vanished in a system upgrade, but Ubuntu's archive still ships
the packages, `dpkg -x` needs no sudo, and forty minutes later the placer
reported `rPLL: 1/1 100%` and routed both clock nets on global resources. The
full chain now runs Verilog → yosys → nextpnr → gowin_pack → a bitstream whose
PLL tile carries the stock's exact configuration. One script reproduces it
(`work/s1b_pll/run_stockrep_fullflow.sh`, documented in the progress log).

Two traps joined the ledger on the way: tying an rPLL's dynamic-adjust ports to
constants makes the router fail with two drivers on one wire (leave unused
dynamic pins floating; the portmap says why, roughly), and yosys auto-loads a
Gowin sim library that *declares* the generic rPLL — so parameter overrides
must use its names, which is not quite the primitive this die actually has.

Which brings us to the number that started behaving. UG286 §2.3.1 turns out to
be a section written for our exact device family (GW1N-1P5/GW1N-2), and §5.3
names the real macro: **PLLO**, four output channels, each with its own
divider. Its formula chain plus the datasheet's VCO window (400–800 MHz for
this family, DS100 Table 3-21) applied to the decoded literal values gives one
solution that satisfies every constraint at once: 25 MHz in, ÷1 input, ×2
feedback, channel A at 50 MHz, VCO at 50 × 10 = **500 MHz — dead centre of the
window** — and B/C/D at **62.5 / 125 / 125 MHz**. The earlier "impossible
50 MHz VCO" was an artifact of applying the single-output rPLL formulas to a
four-channel macro. And 125 MHz plus double-data-rate sampling would finally
reconcile the old "250 MS/s" note against everything else known about this
board.

We do not have a probe on it yet. So the prediction sheet went public instead
([docs/11](../../reverse_engineering/fpga-bitstream/docs/11-bench-prediction-sheet.md)):
measure the ADC-clock forwarder, and every plausible outcome discriminates
between the remaining hypotheses — {50, 62.5, 125} MHz confirms the literal
model and tells you which channel feeds the ADC; anything else falsifies a
specific branch, with the fallback arithmetic pre-computed. This is the ask
that turned from "please probe something" into "here is how your measurement
settles a question."

## Act II: the hunt that found nothing — and why that was the answer

Meanwhile the DMM thread still owed everyone an FPGA-side analysis of the
USART2 meter channel ("where does the FPGA format those 0x5A 0xA5 frames?").
The honest start was an IO census of the stock image: 75 primitives, 30 tiles,
every pad classified or registered as unexplained. Then a cone tracer, because
"does any pad feed UART-like logic?" deserves a graph walk, not a vibe. The
tracer taught its own lesson first: the flat netlist renames wires at tile
boundaries, so naive walks truncate silently — absence-of-evidence through that
tool is weak evidence, and the tool's docstring now says so.

Before grinding through globalization machinery, somebody asked the prior
question: *which endpoint is this bus electrically connected to at all?* The
answer was sitting in our own traced hardware docs the whole time:

- the board inventory (#37) lists a **π122U31 digital isolator** — "isolated
  UART between DMM and MCU" — with breakout test pads on the MCU side;
- `board_revisions.md` identifies the far end by photograph: an **SDIC SD7502**
  meter SoC (LQFP-64, its own 8 MHz crystal), with the sanded early board
  sharing footprint, pinout and wire protocol;
- the V1.4 system map (#88) had already re-labelled PA2/PA3 as "meter SoC UART
  across the isolator (traced)", and identified **PC11 as the SoC power line**;
- and the firmware's most mysterious constant resolved itself: the "measured
  wake 1380 ms" beside the SoC-wait timeout is the *meter chip booting*. It
  always was. Fabric logic does not take 1.4 seconds to wake up; meter SoCs do.

So: **the FPGA is not on the USART2 bus.** There is no FPGA-side UART logic to
find — the scope image's silence is not a gap in our decode, it is the correct
answer. Every document that called USART2 the "FPGA command channel" had
inherited a Ghidra-side assumption (what bytes meant) instead of a trace (where
they go), and our own working agenda repeated it back. Observed bytes on a pin
do not identify the far-end endpoint. Filed under attribution discipline, the
same family as every other negative result in this log.

The silver linings are concrete. The "clean DMM rebuild" idea stops being a
bitstream project at all — OpenScope already talks to the meter chip directly,
so the remaining work is protocol mastery of the SD750x family and decoder
corner cases, which is cheap. The dual-bitstream theory loses its motivating
case (a second FPGA image, if one exists, is now pure curiosity — and the
security bit still stands in the way of checking). And the help-wanted list
gains a better ask: the isolator's MCU-side RX/TX pads can be logged with an
ordinary USB-serial adapter, so anyone with a screwdriver can capture meter
traffic across functions and ranges and feed the decoder corpus.

## What changes for readers and contributors

1. **Errata banners** now sit atop `ARCHITECTURE.md` and
   `FPGA_PROTOCOL_COMPLETE.md`: their "USART2 = FPGA command channel" sections
   are superseded by the traced meter-SoC architecture. Original text preserved;
   corrections point here.
2. **The bench asks sharpened**: measure the ADC clock against the prediction
   sheet's discrimination table; or tap the isolator pads and capture the meter
   bus. Both are one-tool contributions with named open questions attached.
3. **The record**: progress-log entries M39–M43 carry everything above with
   repro commands; tools `m39`–`m43` (fuse differentials, tile decoding,
   stock-replication gates, IO census/cone tracer) live in
   [`fpga-bitstream/tools/`](../../reverse_engineering/fpga-bitstream/README.md).

As ever: properly measured negatives are the thing that stops the next person
repeating you. This week the strongest negative was a whole bus — and finding
it cost less than the trace we expected to need, because the repo had already
written the answer down and we were reading the wrong file first.
