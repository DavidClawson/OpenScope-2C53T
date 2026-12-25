# FPGA bitstream reverse engineering — GW1N-UV2

The FPGA-internal half of the 2C53T reverse-engineering effort. Where
`../FPGA_PROTOCOL_COMPLETE.md` documents the MCU-side protocol view (SPI3 bulk
ADC ↔ FPGA; note its USART2 sections carry an erratum banner — that bus
terminates on the isolated SD750x meter SoC, not the FPGA), this directory
documents the **stock FPGA bitstream itself** — decoded from the binary with an open-source
toolchain (apicula/Project Apicula fork + vendored patches), cross-validated
against the vendor Gowin Education toolchain used as an oracle.

Device: **Gowin GW1N-UV2** (GW1N-2 family, IDCODE `0x0120681B`), 19×20 tile
grid, 2304 LUT / 1728 FF / 1728 ALU slots (chipdb bel census), 4 BSRAM,
one PLL (per UG286 §2.3.1/§5.3 this die family's macro is the four-channel
**PLLO**; the unpacker names it rPLL), no DSP.

> **This led to our own design.** It runs on the scope, and you can build it
> yourself: see [`fpga/`](../../fpga/) and the [guide](../../docs/fpga_guide.md).

## Contents

- `docs/00-background.md` — the device, the "wall" (no GW1N-2 support in
  apicula 0.32), and the differential-fuzzing methodology overview.
- `docs/02-methodology.md` — how the oracle campaigns work (one variable at
  a time, twin designs, bit-level diffs).
- `docs/06-progress-log.md` — **the full honest record, M0–M67**: every
  finding, every falsified hypothesis, every method trap, with repro commands.
- `docs/07-architecture-headroom.md` — utilization, spatial layout, the
  four-independent-channels dataflow finding, dual-bitstream model.
- `docs/09-custom-bitstream-plan.md` — the consolidated blueprint for a custom
  bitstream: verified architecture, mechanism toolbox, decisions D1–D6
  (incl. the multi-bitstream mode library), staged plan S0–S6, improvement
  menu, open-items register. Carries M43-era annotations where newer findings
  reopened older theories.
- `docs/11-bench-prediction-sheet.md` — the ADC-clock measurement as a
  discrimination experiment: computed candidate rates {50, 62.5, 125} MHz from
  the decoded PLL config + datasheet limits, and what each measured outcome
  would mean. **Answered 2026-12-24: 125 MHz** ([#183](https://github.com/DavidClawson/OpenScope-2C53T/issues/183)).
- `tools/` — the analysis scripts (each milestone's tool; run order and
  dependencies are documented in the progress log), the vendored apicula
  patches (`tools/patches/` — the GW1N-2 chipdb/unpacker support, staged for
  a separate upstream contribution), the validated yosys→nextpnr→gowin_pack
  round-trip example (`tools/roundtrip-example/`), and
  `bsram_alias_map.json` (BSRAM macro-internal alias map extracted from the
  chipdb).
- `tools/gowin-env.sh` — headless Gowin Education (`gw_sh`) environment setup
  (QT offscreen + LD_PRELOAD workaround).
- `rtl/` — **RTL rebuilt from the decoded analysis**, two distinct kinds: a
  *faithful port* (`spi_receiver.v` — deliberately bit-equivalent to the
  decoded stock FSM, trace-verified) and *functional clean-room modules*
  (protocol / router / window — same wire behavior, free architecture, with
  epistemic tags [F]/[H]/[A] marking fact vs hypothesis vs modeling choice);
  plus the `s2_core_top` integration and the S3 capture front end
  (`adc_front.v` — DDR pad sampling to 18-bit BSRAM words, functional). Stock-cell lineage lives in each file's
  header comments; `rtl/README.md` documents design decisions and what is
  deliberately *not* claimed.
- `tb/` — runnable acceptance tests (see `tb/README.md` for standalone
  commands): stock-trace replay, protocol conformance, end-to-end pipeline,
  capture front end. Includes the small behavioral trace projection and the
  gate-sim-derived golden vectors (`tb/golden/`) so every test runs without
  workspace artifacts.

## What is deliberately NOT here

- **No FNIRSI binaries.** The stock bitstream content already lives in
  `../../fpga_bitstream/` (maintainer decision: analysis artifacts public,
  take-down if FNIRSI ever reaches out). Nothing in this directory embeds the
  stock bitstream beyond small quoted fragments in the docs.
- **No unpacked netlists / work artifacts** — they are large and regenerable
  (see below).
- **No apicula fork checkout** — GW1N-2 support is captured as the staged
  patches in `tools/patches/` and is being contributed upstream separately.

## Regenerating the artifacts

With a Gowin Education install (V1.9.11.03 works; device shipped as the
GW1N-1P5C proxy — same silicon, IDCODE verified):

1. Apply `tools/patches/` (0000…0012, in order) to an apicula tree and build
   the GW1N-2 chipdb:
   `python -m apycula.chipdb_builder GW1N-2`
2. Unpack the stock bitstream (the `.fs` in `../../fpga_bitstream/`):
   `python -m apycula.gowin_unpack -d GW1N-2 ../../fpga_bitstream/scope_bitstream_2c53t_v120.fs -o scope_unpacked.v`
3. The milestone tools (`tools/m*.py`) then reproduce every table/trace in
   the progress log; each tool's docstring gives its purpose and the exact
   repro command is in the corresponding log entry.

## Status / where this is heading

The RE phase is complete (M38), with three postscripts since. **M39/M40**: the
stock rPLL *did* carry a full configuration — on the zero-bel config tile
directly below the interface tile (ttyp 88 @ (1,0)), holding the vendor's
native 1351-row attribute table that bel-gated decoding had never consulted;
stock's config decodes bit-exact (round-trip 103/103 bits). **M41/M42**: the
open toolchain now *writes* it back — a raw-inject pack path passed three
validation gates (stock replication bit-exact; two-field edit moved exactly
three bits inside their encoding bands; legacy paths untouched), and the
rebuilt nextpnr places the PLL end-to-end from Verilog (`rPLL: 1/1`, clean
routing). UG286's die-exclusive sections then identified the macro as the
four-channel PLLO, making the decoded values numerically consistent for the
first time (VCO 500 MHz ∈ [400,800] datasheet window; channels {50, 62.5,
125} MHz — bench discrimination table in `docs/11`). **M43**: the hunt for
FPGA-side USART2 logic closed as a traced negative — that bus faces the
isolated SD750x meter SoC, not the FPGA; the scope image's silence was the
correct answer, and several older theories were re-opened or reframed in the
plan doc's annotations. **M44/M45**: globalized cone tracing plus a full pad census — the
top-edge "bus" resolved as mostly *phantom* (36 IBUF pairs instantiated,
only 10 bonded top positions exist on the 48-pin package), the mystery
right-edge output located at pin 32 with its driving register named, and
dedicated PLL-feedback pins (LPLL_T_FB/LPLL_C_FB) found bonded-but-unused
by fabric. **M46–M49 — the RTL era begins**: the decoded receiver is reborn
as clean parameterized Verilog passing a *stricter* test than the one that
decoded it (`rtl/spi_receiver.v`, 79/79 exact transitions vs the stock
netlist trace); a functional protocol layer (CSN framing, byte assembly),
exchange router, and epistemically-tagged behavioral window model follow
(`rtl/`, acceptance-tested in `tb/` — all runnable standalone); the composed
core synthesizes end-to-end to a packed bitstream on the open toolchain at
~5% die utilization (`s2_core_top`). **M50–M54 — the capture path (stage S3)**:
the 15 DDR inputs (8 CH1, 7 CH2) and the four BSRAM write ports are mapped at
fuse level (scope buffers 0/3 write on the ADC-capture clock, buffers 1/2 on a
separate global); the August gate-level capture simulations were recovered
and rerun bit-identical; CH2's write enable was decoded (it shares CH1's run
flop, with its own inhibit) and CH2 captured in simulation for the first
time; both channels' bit layouts are solved; slot-level tracing rebuilds the
CH1 buffer byte for byte and explains, with one aliasing law, three older
"mysteries" that were artifacts of sampling a 2-cycle lane on every second
edge. `rtl/adc_front.v` reproduces the CH2 golden vector with zero mismatches.
What remains: the CH2 bottom lane, four CH1 bits that need a parity-breaking
stimulus, the window CDC composition, the semantic decode of the arm-write
addresses (open on both RE sides), the TX/readback direction (S4), and bench
validation. Highlights still
standing: receiver FSM decoded + edge-verified; clock tree decoded; BSRAM
subsystem mapped; capture path traced to the bit. The plan lives in `docs/09-custom-bitstream-plan.md` —
stages S0 (bench verification; prediction sheet ready) through S6.
