# The PLL was never configured

**2026-12-09** · FPGA bitstream RE · the hood is open

> **Correction (2026-12-10):** this entry's central claim — zero design
> configuration — holds only for the tile examined (R1C1, the PLL *interface*
> tile). The configuration exists, on the zero-bel tile directly below it,
> which our bel-gated decoder never consulted. Full story and the decoded
> stock configuration: **[One tile down](2026-12-10-one-tile-down.md)**. The
> original text is preserved below unedited; the progress log carries an
> addendum at M32 as well.

The MCU side of this scope was reverse-engineered first: Ghidra, 309 named
functions, the full command protocol ([FPGA_PROTOCOL_COMPLETE.md](../../reverse_engineering/FPGA_PROTOCOL_COMPLETE.md)).
This session did the other half — decoding the **stock FPGA bitstream itself**,
the GW1N-UV2 configuration that the MCU streams over SPI3 at every boot. The
complete record (38 milestones, every falsified hypothesis, every method trap,
repro commands) now lives in
[`reverse_engineering/fpga-bitstream/`](../../reverse_engineering/fpga-bitstream/README.md),
built on an apicula fork with GW1N-2 support written for this project (the
patches are staged for a separate upstream contribution) and the vendor Gowin
Education toolchain used as an oracle.

## The headline: zero fuses for the one PLL

The stock design routes its acquisition clock domains — capture writes, the
ADC data-capture path, the ADC sample-clock forwarder — from the rPLL's output
pins. Bit-level verified: the spine taps are programmed from the PLL's clock
outputs and nothing else drives them.

So we went looking for the PLL's configuration. It isn't there. The PLL tile's
attribute region decodes to exactly three fuses — regulator trims — and a
differential against three unrelated probe bitstreams showed those trims are
**identical in every bitstream this toolchain produces**. Boilerplate, not
design. No input dividers, no feedback dividers, no output dividers, no bypass
bits, no input-mux selection. The three fabric clock-input muxes of the PLL
tile carry **zero programmed bits** across all 28 candidate sources each. And
the `rPLL` "instance" the unpacker emits turns out to be a chipdb artifact:
every GW1N-2 bitstream, including a three-flip-flop blinky, emits the identical
instance. We had been treating a phantom as a component.

The part still works on the bench, so the PLL must be alive somehow. The
consistent explanation — tagged hypothesis-grade in the plan, because dedicated
paths have no fuses by definition — is a **hardwired input plus power-on
default dividers**. Geography supports it: the PLL tile, the PLL feedback pins
(IOL4A/B), and the 25 MHz oscillator site (IOL5A) are three tiles apart in the
same column, and the oscillator's input buffer is already proven to ride a
dedicated hardwired path to the system clock domain. The open question is the
one probe can answer: **what frequency actually comes out of the ADC-clock
forwarder?** That's now a Help-Wanted ask (README §3c). A "250 MS/s" claim in
the old protocol notes, 60 MHz SPI3 physics, a 25 MHz oscillator and an
unconfigured PLL cannot all be right at once; measuring settles which.

## What else came out of the hood

- **The SPI receiver is decoded and edge-verified.** The command path is a
  CSN-gated SI deserializer: a 2-bit phase counter plus a 6-stage shift
  register, replayed 80/80 edges in simulation against the stock netlist. The
  arm sequence the MCU sends (0108/0203/0600/0700/08AD) lands in a 5-flop
  register bank whose cone we traced to the capture-window logic.
- **The BSRAM subsystem is mapped.** All 36 block-select pins across the four
  buffers tie to ground — static block selection, the pattern Gowin's own
  documentation recommends (constants + CE-gate decode). The dynamic behaviour
  lives in the clock-enable pins. The two capture buffers are **rate-crossing**:
  written on the PLL-rate net, read on the 25 MHz oscillator net, with window
  state registered in *both* domains — a textbook CDC handshake. The readout
  path runs end-to-end in the netlist: six live output lanes per buffer →
  routing channels → a 1296-deep MUX2 cascade → the SO pad, with the output
  enable gated by a receiver-adjacent flop.
- **The left-edge ODDR is not a signal generator.** A June reading of the
  netlist called it a DAC/sig-gen output. Its data inputs are constants —
  D0=1, D1=0 — which makes it a clock *forwarder*: it outputs the PLL-rate
  clock itself, to the ADC. The old guess is falsified; the naming in the
  clock-domain analysis ("ADC-forward") stands.
- **The old headroom numbers were half right.** Capacities (2304 LUT / 1728 FF
  — confirmed independently by a chipdb bel census) were correct; utilization
  was wrong, because the M5-era netlist silently missed all 493 DFFSE
  instances. 879 + 493 = 1372 = the current census, exactly. Real register
  headroom is ~18%, not ~49%; LUT headroom (~55%) stands. Feature scoping now
  budgets against the corrected numbers.
- **A naming trap that cost a debugging cycle**: pip-table source names
  (`W212`) and netlist wire names (`R10C4_W21`) are the *same wire* — the
  unpacker localizes long-wire segments to their root tile. An apparent
  "the fuses and the netlist disagree" contradiction was that, and nothing
  more. Compare through `wire2global` before believing a discrepancy.

## Where this is heading

The plan is written: [`docs/09-custom-bitstream-plan.md`](../../reverse_engineering/fpga-bitstream/docs/09-custom-bitstream-plan.md)
— decisions D1–D6, stages S0–S6. The most interesting structural decision
(**D6**) is a **library of mode bitstreams**: the stock firmware already runs
this architecture (a DMM image self-boots from FPGA flash; the MCU streams the
scope image over SPI3), so the end-state is one parameterized RTL core built
per mode — DMM/fallback, stock-compatible scope, scope-plus-triggers,
high-rate specialty, debug — selected by the MCU and streamed on confirm, with
the flash image as the universal fallback. The stock DMM image is itself a
candidate for replacement: it emits 12-byte USART2 frames (BCD digits +
status + range) that the community decoder has been chasing corner cases on
(see the meter PRs). With both sides editable, the format can simply be
*fixed* — a clean M0 rebuild with a well-defined contract.

Everything in the new directory regenerates from the public stock `.fs` in
`fpga_bitstream/`; no FNIRSI binaries and no unpacked netlists are included.
Negative results are in the progress log too — including the "frozen bit
counter" story we had to retract (the receiver cycles fine; the old sim's
floating resets were the artifact) and a force-based tie-off experiment that
turned out to be instrument artifact, not silicon behavior. As the devlog
philosophy goes: properly measured negatives are the thing that stops the next
person repeating it.
