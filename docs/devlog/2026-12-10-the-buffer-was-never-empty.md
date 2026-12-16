# The buffer was never empty

**2026-12-10** (published 2026-12-15) · FPGA bitstream RE · [progress log M50–M54](../../reverse_engineering/fpga-bitstream/docs/06-progress-log.md)

Part five of the December FPGA series, and the start of stage S3 of the
[custom-bitstream plan](../../reverse_engineering/fpga-bitstream/docs/09-custom-bitstream-plan.md):
the capture path, from the ADC pads into the four block RAMs. Most of the
night went into finding out which of our own instruments were lying.

## The reference data was never lost

Every clean-room module so far has been tested against something the stock
design actually did. For the capture path that means the gate-level
simulations from August, which earlier log entries had written off as lost.
They weren't. The whole workspace was sitting in a directory the search had
never looked in, because it searched a relative path. Today's toolchain
reran it and produced **bit-identical** BSRAM dumps, four months and one
toolchain drift later. That gave us reference vectors, and it settled an
old question along the way. Doubling the capture window left the dump
unchanged, so the "one buffer, then halt" behaviour is now a gate-level
fact rather than an assumption of our behavioral model.

## Three instruments lied about CH2

- **The loader.** CH2's buffer read as empty for hours while the model's own
  write probe fired 15,000 times. The hex loader silently dropped any word
  containing a floating bit, and every CH2 word has floating bits because
  CH2 has only seven pads where CH1 has eight. The buffer was full the whole
  time. The loader now reports floating words instead of dropping them.
- **The hex display.** `%h` prints the whole nibble as `Z` when any one bit
  is floating. So the floating bit 7 hid live bits 4–6 in every dump, and it
  fooled the classifier twice. The rule now: never infer per-bit state from
  hex text, probe the instance pins.
- **A throwaway parser.** It counted the dump's `// 0x…` comment lines as
  data and produced a CH2 "stride 17" that went into the log before anyone
  noticed. The correction sits next to the original entry, which is kept.

Underneath all that, the real result is exact. CH2's write enable is CH1's
run flop ANDed with an inhibit flop of its own (decoded, then forced in
simulation to prove it). Both channels' bit layouts are solved: CH1 uses
bits 0–7 and 9–16, CH2 bits 0–6 and 9–15. The holes are where the 7-versus-8
pad asymmetry and two read-port-shared wires predict them. CH2's top lane
decodes 256 of 256 words against the regenerated test ramp.

## One law, three mysteries

CH1 never decoded cleanly. The best continuity score was 55.8% back in
August, and the heads of the captured ramp jumped +1, +7, +1, +7. Slot-level
tracing (logging every write edge during capture) settled it in two steps:

1. Replaying the trace rebuilds the CH1 buffer **byte for byte**, all 256
   words, all 18 bits. Nothing hides between the pin and the memory.
2. The stimulus advances two samples per logged clock edge, so the
   lowest-order data lane, which has a period of two, looks **constant** at
   the sampling instant.

That one aliasing law accounts for the 55.8% ceiling, the pair-jump heads,
and a pad that seemed to have no partner in the walking-one test. It also
means CH1 has no simple arithmetic decode. The CH1 reference is the
reconstruction itself.

## The first capture RTL

`rtl/adc_front.v` is the S3 front end: DDR sampling of the pads into 18-bit
words, with the solved layouts built in. Against the stock-derived CH2
vector it gets **zero mismatches**. Then the aliasing law was turned into a
prediction for our own core: CH1 must show at least one stuck low bit and
advance exactly +2 per word. Both held on the first run, in an
implementation that shares no code with stock. 18 of 18 checks pass. The
test ships with its golden vector in
[`tb/golden/`](../../reverse_engineering/fpga-bitstream/tb/README.md), so it
runs from this repo with any Icarus Verilog. Corrupting ten lines of that
vector makes it fail, as it should.

## What this is not

Still nothing on silicon, and still no working scope image. Open items: CH2's
bottom lane (structured, but not the clean twin of the top lane), four CH1
bits that need a parity-breaking stimulus to attribute, the window CDC
composition, readback (S4), and what each arm-write address means. The
[bench prediction sheet](../../reverse_engineering/fpga-bitstream/docs/11-bench-prediction-sheet.md)
is still the most valuable single measurement in the stack: one probe on
the ADC clock.
