# One tile down

**2026-12-10** · FPGA bitstream RE · second entry on the stock PLL

Yesterday's headline said the stock rPLL carries **zero design fuses**: an
interface tile with regulator-trim boilerplate, outputs routed to the
acquisition clock domains, and no divider configuration anywhere
([The PLL was never configured](2026-12-09-the-pll-was-never-configured.md)).
Today we found the configuration. It was on the tile directly below the one we
were reading — a tile with no logic primitives on it at all, which is exactly
why our decoder had never looked.

## How we tripped over it

The task was mundane: S1b from the [custom-bitstream
plan](../../reverse_engineering/fpga-bitstream/docs/09-custom-bitstream-plan.md) —
*can the open toolchain configure an rPLL on this part?* The running nextpnr
couldn't even place one (its embedded chipdb predates our GW1N-2 bring-up), so
we bypassed placement with a hand-crafted netlist: one cell, `rPLL`, bound to
the single PLL tile, two variants with different divider values, packed through
apycula's `gowin_pack`.

Both variants produced bitstreams whose PLL tile was **bit-identical** to each
other and to the unconfigured baseline. Not an error — `gowin_pack` exited 0.
The tile came back carrying six default-config fragments on a single row and
nothing else — no trim boilerplate (which even the vendor flow always writes),
and not one divider bit landed. Silently.

Root cause, one layer down: the Education toolchain's device file for this die
(`GW1N-1P5C.fse` — same silicon as the scope's GW1N-UV2, per the IDCODE check)
gives the PLL *interface* tile (ttyp 50) a **seven-row** attribute-fuse table.
The trim values yesterday's post found. That's the whole table. It also
explains, at the data level, error EX0312 ("no rPLL library"): the bundle
physically cannot express divider configuration on that tile, so the vendor
router was never going to offer one.

The tempting fix — transplant the rich 190-row PLL table from the upstream
GW1N-1 chipdb, same die family — died under measurement: attribute index spaces
are per-device enumerations (1366 of 1367 indices mean different things across
the two families), only 51 of the 190 entries are even expressible in this
die's schema, and the trim codes are die-specific. A "transplant" would have
been fabrication with extra steps. Logged as *do not retry*.

So: enumerate **every** shortval table in **every** device file we ship. One
hit mattered. Same file, ttyp **88**: a **1351-row** PLL attribute table —
complete, native, key-compatible with the shared logicinfo enumeration. And
ttyp 88 sits on the grid at **(1, 0)** — the tile immediately below the PLL
interface tile. It has **zero bels**: routing pips and a fuse array, no logic
primitives. Apicula decodes tile attributes by iterating a tile's bels
(`if name.startswith("RPLL")`), and a tile with no bels contributes nothing.
Every PLL analysis in this project — thirty-some milestones deep — had been
reading the interface tile and calling it a day.

## What the neighbor was carrying

Stock's tile (1,0): 275 set bits. 172 of them route signals through the tile
(it sits on clock paths — consistent with everything the clock-tree analyses
found). The other **103** decode, cleanly and completely, against the 1351-row
table — structured field banks per attribute family, zero residual bits:

- `INSEL=CLKIN0` — the **dedicated input** is selected. Yesterday's geography
  hypothesis (oscillator hardwired to the PLL's dedicated path) is now
  fuse-proven fact.
- `IDIV_SEL=0` (÷1), `FBDIV_SEL=1` (×2), `FBSEL=CLKFB3` — explicit divider and
  feedback configuration. The "runs on power-on defaults" half of yesterday's
  story: falsified.
- `DIVA=10, DIVB=8, DIVC=4, DIVD=4` plus `CKA–CKD` enables — four output
  divider stages, individually programmed.
- `ICPSEL=50, LPR=26, FLDCOUNT=16` — the charge-pump/loop-filter trio. These
  are exactly the three quantities apicula's own PLL math computes from a
  target frequency; seeing them here, independently, corroborates that the
  field names mean what they say.
- Duty trims, phase-scan settings, power/reset enables at their standard states.

And the decode is not a vibe: **reconstructing the fuse bits from those
decoded fields reproduces the tile exactly — 103 bits, zero missing, zero
extra.** The vendor decoder's maximal-consistent assignment round-trips
bit-for-bit against stock.

Two controls close the loop. All eighteen gw_sh-generated probe bitstreams
have *empty* tiles at (1,0) — the Education flow never programmed this surface,
consistent with its seven-row stub. Whatever wrote the stock configuration was
not the Education toolchain: a full-license IDE or bespoke bitstream authoring
(small data point toward how much FNIRSI's factory tooling knew). And a
grid-wide sweep — every zero-bel tile, the only class that can hide from a
bel-gated decode — finds exactly one tile with unexplained attribute bits:
(1,0). The blind spot was one tile wide, and it is decoded.

## Lesson, filed honestly

The tempting summary is "our tool was broken." The truer one is narrower and
more useful: **the negative result was real, and scoped wrong.** "Zero design
configuration" was true of the tile under examination. The examination covered
wherever primitives lived; the configuration lived where none did. Bel-gated
decoding is a sensible default for logic tiles and a silent exclusion rule for
config-only ones — an assumption baked into the reader, invisible until someone
asks a question that needs the excluded surface.

Also filed: *silent success is the worst failure mode.* `gowin_pack` exited 0,
the unpacker emitted its phantom rPLL instance (a chipdb artifact we'd already
named as such), and everything "worked." What caught it was the project's
standing discipline — differential testing against probe bitstreams and
bit-level tile diffs, the same machinery that originally exposed the trim
boilerplate. Properly measured negatives remain the thing that stops the next
person repeating you; today they also stopped us publishing a confident second
wrong answer.

## What changes downstream

- The custom-bitstream plan's decision **D1(b)** (explicit PLL configuration)
  now has a concrete mechanism: point the packer's PLL branch at the native
  1351-row table. Stock-replication mode means writing those 39 decoded fields
  verbatim; a computed mode means choosing dividers ourselves. Both are
  writable today, in principle, with validation gated on a byte-diff against
  stock's tile region.
- The bench ask sharpens. One Saleae channel on the ADC-clock forwarder now
  arbitrates *two* questions: the sample-rate plan, and the divider semantics —
  because the naive reading (25 MHz dedicated input × 2 feedback) implies a
  50 MHz VCO, implausibly low for this class of part, so either the field
  encodings differ from the obvious reading or the input isn't what we think.
  The measurement picks the branch. (Tagged H-FREQ-SEM in the open-items
  register, alongside the DIV↔output-stage mapping.)
- Absolute confirmation remains deferred to silicon, as all fuse archaeology
  eventually is: write a known configuration, measure the output clock.

Full record: [M39/M40 in the progress
log](../../reverse_engineering/fpga-bitstream/docs/06-progress-log.md) (with the
M32 correction addendum posted in place), decoders in `tools/m39_pll_fuses.py`
and `tools/m40_pll_tile10.py`.
