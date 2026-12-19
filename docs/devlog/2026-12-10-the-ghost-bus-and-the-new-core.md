# The ghost bus and the new core

**2026-12-10** · FPGA bitstream RE · [progress log M44–M49](../../reverse_engineering/fpga-bitstream/docs/06-progress-log.md)

Two stories in one evening, and the second only worked because of how the
first ended.

## Act I: a 36-line bus that isn't there

The netlist instantiates input buffers along the top edge — pairs after
pairs, a whole bus by instance count. But the pad census ([M45](../../reverse_engineering/fpga-bitstream/tools/m45_pad_census.py),
built on the [globalized cone tracer](../../reverse_engineering/fpga-bitstream/tools/m44_global_cones.py))
did the package arithmetic first: the QFN48XF table lists exactly 40 IO
positions + 8 power pins — the 48-pin budget is exhausted — and only **ten**
top-edge positions are bonded at all (JTAG, a clock pair, DONE/READY, a bare
pair). Most of those "bus" pairs sit on sites with no pin to bond to, and
their cones prove it independently: every phantom shows the same local
signature and propagates nowhere. Floating inputs with residual programming.

The census also paid forward two located answers: the mystery right-edge
output is **pin 32**, driven by a named register at tile R12C7 (ask #3 in the
[README](../../README.md) now says exactly what to probe), and the dedicated
PLL-feedback pins (LPLL_T_FB/LPLL_C_FB, pins 2/3) are bonded but unused by
fabric — a sharp question for whoever has PCB photos (ask #5). Method note
filed the honest way: *table-absent ≠ unbonded* — three live signals ride
sites missing from the table — so the phantom conclusion rests on the pin
budget math, not on absence alone. One curiosity fell out along the way: two
right-edge positions are listed in the package table yet rejected by the
chipdb's own bank map, while stock instantiates an input buffer at one of
them anyway. Logged, not resolved.

## Act II: the decoded logic becomes writable again

With the physical picture settled, stage S2 of the custom-bitstream plan
started: turn the reverse-engineered behavior into RTL a human can edit.

- **The receiver was reborn first** — the FSM decoded weeks ago (gated SI
  deserializer: 2-bit phase counter + 6-stage shift), ported signal-by-signal
  with its stock-cell lineage in comments. The acceptance test is stricter
  than the analysis that produced it: replaying the canonical stock trace and
  demanding *exact* 14-bit state equality on every transition. Result:
  **79/79, first run**.
- **Then the protocol layer** — CSN framing, MSB-first byte assembly, abort
  recovery — passing six conformance tests including the handshake's
  clock-while-deasserted flush bytes and back-to-back exchanges. And with it,
  a physics lesson that took two falsified designs to learn: **a slave clocked
  only by SCLK cannot see a chip-select gap while the bus idles.** Zero edges
  means zero observations. The fix (CSN as asynchronous clear, levels exposed
  to consumers) is now a reference pattern in the code — and its corollary
  ("one-cycle" strobes are *levels* on a parked bus) caught a second bug of
  the same family the same night.
- **The arm-writes now do something.** An exchange router and a behavioral
  window model reproduce the stock capture-window *mechanism* end-to-end in
  sim: an arm-write opens the window, the fill counter freezes at capacity —
  the one-buffer-then-halt pathology, reproduced — and a re-arm restarts it.
  What each address *means* remains honestly undecoded on both sides of the
  RE (bitstream cones and MCU firmware); those slots are labeled parameters,
  not guesses baked in hardware. (Trap defused en route: the big command
  tables in the protocol doc are the *meter SoC's* USART space — mining them
  for FPGA semantics would have been fabrication.)
- **And it composes.** The whole functional stack — pads to window —
  synthesizes end-to-end on the open toolchain into a packed bitstream at
  **~5% die utilization**. There is room for the entire capture path and then
  some.

## What this is not

Not a working scope image, and nothing written to silicon. The remaining
structure between here and that: the capture datapath (stage S3), the TX/
readback direction (S4), the semantic decode, and bench validation. The
[bench prediction sheet](../../reverse_engineering/fpga-bitstream/docs/11-bench-prediction-sheet.md)
is still the single highest-value measurement anywhere in the stack — one
probe on the ADC clock settles the frequency story everything else assumes.

For followers of [Komzpa's editable-RTL thread (#24)](https://github.com/DavidClawson/OpenScope-2C53T/issues/24):
this is that direction arriving — every module above is small, commented, and
acceptance-tested against observed stock behavior rather than hope.
