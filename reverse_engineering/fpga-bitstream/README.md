# FPGA bitstream reverse engineering — GW1N-UV2

The FPGA-internal half of the 2C53T reverse-engineering effort. Where
`../FPGA_PROTOCOL_COMPLETE.md` documents the MCU↔FPGA protocol from the MCU
side (USART2 commands/meter, SPI3 bulk ADC), this directory documents the
**stock FPGA bitstream itself** — decoded from the binary with an open-source
toolchain (apicula/Project Apicula fork + vendored patches), cross-validated
against the vendor Gowin Education toolchain used as an oracle.

Device: **Gowin GW1N-UV2** (GW1N-2 family, IDCODE `0x0120681B`), 19×20 tile
grid, 2304 LUT / 1728 FF / 1728 ALU slots (chipdb bel census), 4 BSRAM,
1 rPLL, no DSP.

## Contents

- `docs/00-background.md` — the device, the "wall" (no GW1N-2 support in
  apicula 0.32), and the differential-fuzzing methodology overview.
- `docs/02-methodology.md` — how the oracle campaigns work (one variable at
  a time, twin designs, bit-level diffs).
- `docs/06-progress-log.md` — **the full honest record, M0–M38**: every
  finding, every falsified hypothesis, every method trap, with repro commands.
- `docs/07-architecture-headroom.md` — utilization, spatial layout, the
  four-independent-channels dataflow finding, dual-bitstream model.
- `docs/09-custom-bitstream-plan.md` — the consolidated blueprint for a custom
  bitstream: verified architecture, mechanism toolbox, decisions D1–D6
  (incl. the multi-bitstream mode library), staged plan S0–S6, improvement
  menu, open-items register.
- `tools/` — the analysis scripts (each milestone's tool; run order and
  dependencies are documented in the progress log), the vendored apicula
  patches (`tools/patches/` — the GW1N-2 chipdb/unpacker support, staged for
  a separate upstream contribution), the validated yosys→nextpnr→gowin_pack
  round-trip example (`tools/roundtrip-example/`), and
  `bsram_alias_map.json` (BSRAM macro-internal alias map extracted from the
  chipdb).
- `tools/gowin-env.sh` — headless Gowin Education (`gw_sh`) environment setup
  (QT offscreen + LD_PRELOAD workaround).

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

The RE phase is complete (M38), with one thrilling postscript (M39/M40): the
stock rPLL *did* carry a full configuration — on the zero-bel config tile
directly below the interface tile (ttyp 88 @ (1,0)), holding the vendor's
native 1351-row attribute table that bel-gated decoding had never consulted.
Stock's config decodes from it bit-exact (round-trip: 103/103 bits): dedicated
input selected (`INSEL=CLKIN0`), ÷1/×2 dividers, `FBSEL=CLKFB3`, four output
divider stages, explicit charge-pump settings. Highlights: receiver FSM
decoded + edge-verified; clock tree (BDCLK/spine/dcs/GB domains) decoded;
BSRAM subsystem mapped (static block-select, rate-crossing capture buffers,
CDC window handshake, readout path to the SO pad). The next phase is the
custom bitstream: `docs/09-custom-bitstream-plan.md` — stages S0 (bench
verification) through S6, with the mode-bitstream library (D6) as the
end-state architecture.
