# 09 — Custom Bitstream Plan

> Consolidates M0–M34 (+ M35 addenda) into the blueprint for an enhanced custom
> bitstream targeting the FNIRSI 2C53T FPGA (GW1N-UV2, GW1N-2 family).
> Written 2026-12-09. Every claim cites its milestone (docs/06-progress-log.md),
> tool, or artifact. Hypothesis-grade items are tagged **[H]** with resolution
> paths — none blocks planning; two block *final frequency decisions* (S0).

## 1. Executive summary

The stock design is decoded at mechanism level: receiver FSM (M28), clock tree
(M20–M27), BSRAM control + window CDC + readout structure (M33/M34), PLL config
side (M32: **zero design config — stock runs its PLL unconfigured**). The
recommended path is a **full RTL rebuild** through the proven open toolchain
(yosys → nextpnr-himbaechel → gowin_pack; blinky round-trip validated, M6),
reusing the decoded mechanisms and dropping stock quirks (zero-config PLL,
static BLKSEL, tie-0 compromises). Two hardware verifications (S0) gate the
final clock plan: the ADC clock frequency and the oscillator's physical pin.

Headroom, RESOLVED (M36): chipdb bel census (vendor-data-built, round-trip
validated) = 288 logic tiles × (8 LUT + 6 DFF + 6 ALU) = **2304 LUT / 1728 FF
/ 1728 ALU slots**. Doc-07's capacity figures were right; its utilization was
wrong (M5-era netlist missed all 493 DFFSE instances: 879 + 493 = 1372 =
current census exactly). Doc-00's DS100 "2,304 FF" quote is superseded for
placeable resources. Corrected budgets: LUT4+ALU 1039/2304 (**~55% free**);
register-class 1416/1728 (**~18% free** — 1372 FF + 44 latches; Gowin DFF
bel-configures as FF or latch, same slot pool); ALU 192/1728 (~89% free).
BSRAM 4/4 and "PLL 1/1" remain maxed — though the stock PLL is unconfigured
(M32), so the PLL *resource* question is really a frequency question (D1).

## 2. Verified stock architecture (the blueprint)

### 2.1 Device & resource census (current flat netlist, authoritative)

- Device GW1N-UV2 (IDCODE 0x0120681B); synth part GW1N-UV1P5QN48XFC7/I6 maps
  internally to GW1N-1P5C; 19 rows × 20 cols; netlist naming R{row+1}C{col+1};
  db(0,0) = R1C1 = top-left (M26 mapping: IOL/R{n} ↔ named R{n}C1/C20).
- Cell census: MUX2 1296 · LUT4 847 · DFFE 574 · DFFSE 493 · ALU 192 ·
  DFFCE 148 · DFFRE 147 · IBUF 55 · DLCE 26 · DLE 18 · IDDRC 15 · DFFPE 10 ·
  BSRAM 4 · OBUF 3 · RAM16SDP4 2 · ODDRC 1 · IOBUF 1.
- Live outputs: **3** (SO IOBUF, ADC-clock ODDR, one live OBUF) vs 71 input
  cells — an overwhelmingly input-centric capture front-end; the MCU does the
  heavy lifting.
- Bitstream header (doc 07): uncompressed, **bit_security SET**, **CRC check
  SET**, 722 frames; dual-bitstream model: DMM-only image in internal flash
  (instant-on) + MCU-streamed scope image.

### 2.2 Interface map (site/pin level)

| Site (named = db) | Pkg pin (Education QFN48XF) | Dir | Role | Conf | Ref |
|---|---|---|---|---|---|
| R5C1_A = IOL5A | **absent from table** (CT1113) | in | 25 MHz oscillator → dcs hardwire → GB70; maybe PLL input **[H]** | med | M25/M26/M32 |
| R5C1_B = IOL5B | absent | out | **ADC sample-clock forward**: ODDR D0=1/D1=0 on PLL CLKOUTD (GB50) — outputs the clock itself | high | M35 add. |
| left C1 ×8 IDDRC (R6C1×2,R11C1×2,R15C1×2,R17C1×2) | left-edge pins | in | Channel-0 ADC data (DDR) → BSRAM_0 | high | doc07+M33 |
| right C20 ×7 IDDRC (R3C20×2,R5C20×2,R11C20×2,R13C20×1) | right-edge pins | in | Channel-3 ADC data (DDR) → BSRAM_3 | high | doc07+M33 |
| R19C5_A = IOB5A | pin 16 (SCLK) | in | SPI clock (GB00 domain) — **dedicated SSPI pin** | prov | M28/M31 |
| R19C18_B = IOB18B | pin 24 (SI) | in | SPI data (MCU commands) — dedicated | prov | M28 |
| R19C18_A = IOB18A | pin 23 (SSPI_CS_N) | in | SPI chip-select (receiver gate; LB21/UNK167 source) | strong | M29/M31 |
| R19C5_B = IOB5B | pin 17 (SO) | io | SPI readback (IOBUF; OEN ← R16C5 flop) | prov | M34 |
| R13C20 (right edge) | — | out | live OBUF ← DFFRE:R12C7_DFFE_4 — role unknown (trigger/status/clock?) | fact, role TBD | M35 add. |
| R1C20, R5C1 OBUFs | — | out | **dead** (inputs floating) — do not replicate | prov | M35 add. |
| IOR1B (pin 35), IOB7B (pin 19) | — | in | "gate" pins feeding window cone (M14 gate40/gate10) | fact | M34 |
| top edge (~34 IBUF) | — | in | MCU control/data bus **[H]** | med | doc07 |
| pins 2/3 (LPLL_T/C_FB), 37/38 (DONE/READY), 44-48 (JTAG) | — | — | config/JTAG/PLL-FB — leave untouched | prov | M31 pinout |

Note: doc-07's "16+14 IDDRC" count is superseded — instance census = **15**
(8 left + 7 right). doc-07's "signal generator/DAC" reading of the R5C1 ODDR is
**falsified** (constant D0/D1 pattern = clock forwarder; M25's "ADC-forward"
naming was right).

### 2.3 Clock domains (all bit-proven unless tagged)

| Domain | Source | Path | Consumers | Ref |
|---|---|---|---|---|
| GB00 | SCLK pad | BDCLK inject @R12C10 → SPINE16/24 | 112 FF (receiver + SPI logic) | M22/M26 |
| GB70 | 25 MHz osc (R5C1 IBUF) | **dcs hardwire** P37B/P47B → ghost p3 taps | 306 FF (system/gate domain) | M25/M26; bank assign **[H H1/H2]** |
| GB20 | rPLL F5 (CLKOUTD3) | TRPLL0CLK1 → SPINE18/26 | 77 (IDDRC capture, BSRAM writes, window flop) | M20/M22/M33 |
| GB50 | rPLL F6 (CLKOUTD) | TRPLL0CLK2 → SPINE21/29 | 1 (ADC-clock ODDR) | M20/M33 |
| GB60 | rPLL F4 (CLKOUT) | TRPLL0CLK0 → P46A dcs | R4C11 column tap | M20/M25 |
| rPLL input | **none in bitstream** | fabric muxes zero bits; no dedicated pin in pkg | — | M32 |

**The PLL mystery (M32):** stock programs ZERO PLL config fuses (only boilerplate
regulator trims PLLREG0/107/108=3) and ZERO fabric input; the emitted rPLL
instance is a chipdb artifact. Yet GB20/GB50/GB60 are load-bearing (capture +
ADC clock). Resolution **[H H-PLL-OSC]**: dedicated hardwired input (geography:
PLL db(0,0), FB pins db(2-3,0), osc db(4,0) — one column-0 clock strip) +
power-on default dividers. **Consequence: the actual ADC clock frequency has
never been measured — S0 must measure it before finalizing the clock plan.**

### 2.4 Dataflow & control

- **Four independent channels** (doc 07, disjoint cones): BSRAM_0 ← left ADC,
  BSRAM_3 ← right ADC (rate-crossing: PLL-rate writes, 25 MHz reads — M33);
  BSRAM_1/2 = SCLK-domain pair (MCU-staging **[H]** M33-add vs DMM/secondary
  **[H]** doc07 — unresolved; MCU project can answer).
- **Capture window**: shared state flops registered in BOTH domains
  (DFFPE:R13C4 on PLL net; DFFCE:R8C3 on osc net) = CDC handshake (M33-add).
  Gate functions decoded exactly: 0x3300 = I2&(I3|I0) ×2, buffers, 0xffc0 =
  I1|I3 (BSRAM_1/2 write clock). BLKSEL static (all 36 pins VSS) — vendor-doc
  pattern (constant BLKSEL + CE-gate decode). CEB window cone roots on 3 LB11
  LW nets **[H: CDC-via-LW]** (M34).
- **Command path**: SI → receiver FSM (M28 spec: 2-bit phase counter R17C14 +
  6-stage shift R16C8 + R16C9 stage; CSN-gated; tie-0 = 3 LB21 branches,
  faithful) → 5 ARM flops (writes 0108/0203/0600/0700/08AD) → window/clock
  gating + gate pins (IOR1B/IOB7B) (M34).
- **Readback**: 6 live Q-lane nets per BSRAM (66/72 DO pins are dead-ends) →
  routing channels → MUX2 cascade (1296; R17C12 root region; 5 static + 3
  dynamic SELs) → SO IOBUF; OEN ← receiver-adjacent flop (M34). Full tree
  decode = M12 read-mux question (queued; needed only if format changes).

## 3. Mechanism toolbox (decoded, reusable for the custom build)

| Mechanism | What it does | Status | Ref |
|---|---|---|---|
| BDCLK injection | pad clock → spine | proven (oracle + stock) | M24/M26 |
| CLK2-pip LW entries | flop Q → LW trunk | proven (oracle campaign) | M27 |
| LW trunk location-dependence | trunk = source region | proven | M31 |
| dcs secondary taps | ghost-column GB feeds | proven; **site-hardwired sources only** | M25/M26 |
| GT←SPINE phase rule | column taps → spines | proven (106/106 + vendor confirm) | M21/M22 |
| SPINE source muxes (BUFS row) | global source selection | proven | M20 |
| Receiver FSM spec | CSN-gated SI deserializer | proven (80/80 edges) | M28 |
| BSRAM control surface | static BLKSEL + CE gating + clock plan | proven | M33 |
| Window CDC pattern | dual-domain window flops | proven (LB11 root **[H]**) | M33-add/M34 |
| PLL attr fuse locus | ttyp-88 @(1,0): native 1351-row table; stock config round-trips exactly | **proven** (M40); write path = shortval[88] extension |

## 4. Decisions (with recommendations)

**D1 — PLL strategy** (gated by S0 frequency measurement):
- (a) **No PLL**: derive all domains from the 25 MHz osc via fabric clocking
  (BDCLK/spine — all proven). Only viable if required rates are ≤ ~25–50 MHz
  class (fabric can divide/mux, not multiply).
- (b) **Explicit PLL config**: **alive again after M39/M40.** The Education
  `.fse` for this die ships the COMPLETE native 1351-row PLL attr table —
  under ttyp 88 @ tile (1,0), the zero-bel config tile below the interface
  tile (0,0). Stock's real config decodes+round-trips exactly from it
  (INSEL=CLKIN0, ÷1, ×2, FBSEL=CLKFB3, DIVA-D, pump trio — M40). Path:
  extend gowin_pack's RPLL branch to shortval[88] (key-compatible, shared
  logicinfo); placement via nextpnr rebuild (boost 1.83 available in Ubuntu
  archive; M39 §1 recipe) or hand-placed JSON (trivial — one fixed tile).
- (c) Replicate stock quirk: **superseded** — there was no quirk; stock
  configured its PLL properly (on the tile we weren't looking at). Replicating
  stock = writing the M40-decoded config verbatim (now fully known).
- **Recommendation**: unchanged priority — measure ADC clock first (S0 item 2);
  it now arbitrates H-FREQ-SEM (divider semantics) as well as the rate plan.
  Then (a) if rates allow, else (b) with computed dividers validated against
  the stock config's plausible ranges.

**D2 — Build route**: full RTL rebuild via nextpnr (**recommended**; seed
validated M6) vs stock-frame patching (bin2fs + m27_lw_diff tooling exists;
viable only for micro-edits like clock repoints). Hybrid acceptable.

**D3 — Protocol**: keep MCU compatibility initially (SPI framing, arm writes,
readback format byte-identical to stock) — the MCU project (/home/david/osc)
is editable, so protocol *extensions* can follow in a coordinated second step.

**D4 — BSRAM budget**: 4/4 used. If features need more buffering: fold
BSRAM_1/2's role into the SPI readback path (if MCU-staging hypothesis holds),
shrink capture depth, or use RAM16SDP4 (capacity small). Decision needs D3/S0
inputs (what the MCU actually does with each buffer).

**D5 — Hardware verification bundle (S0)**: oscillator physical pin (vs package
table); ADC part number + rates (board datasheet/teardown); R13C20 OBUF role
(probe); top-edge bus map (MCU project); IOL5B pad accessibility for the ADC
clock; **attempt a JTAG/SPI flash read of the DMM image** (if security bits
allow) — it is tiny (~12 KB class) and would yield the exact DMM format spec;
**reconcile OpenScope's "250 MS/s" SPI3 claim** (FPGA_PROTOCOL_COMPLETE.md)
against 60 MHz SPI3 physics + 25 MHz osc + unconfigured PLL — measure the
forwarded ADC clock.

**D6 — Multi-bitstream mode library (M36 discussion)**: ship a *library* of
mode-specialized images (DMM/instant-on, stock-compatible scope, scope+triggers,
high-rate specialty, debug/loopback) selected by the MCU and streamed on mode
confirm. **Recommended as the end-state architecture** — the stock firmware
already proves the pattern (flash-resident DMM image + MCU-streamed scope image
over SPI3 at every boot). Build it as **one parameterized RTL core + per-mode
build configs** (feature flags: trigger set, buffer allocation, clock plan), so
each image costs one config + one regression run, not a new RE effort. Rules of
thumb: (1) runtime-tunable params (trigger levels, dividers, depths) stay inside
ONE image as config registers — only structurally conflicting feature sets
(BSRAM/PLL allocation, incompatible clock plans) become separate images;
(2) the library lives in MCU flash (~115 KB-class images; the FPGA's 96 Kbit
user flash is too small), streamed with CRC check + DONE wait; (3) the flash
DMM image remains the universal fallback — a failed mode load degrades, never
bricks. Costs/risks: mode-switch latency = reconfig time (measure in S1; whether
mid-session reconfig works at all — RECONFIG_N/mode-pin behavior — is an S0/S1
question); N images = N regression surfaces (mitigate: one source tree,
sim + unpack-diff regression per config); all images share the S1 load-path
proof as a gating dependency. Image taxonomy sketch: M0 DMM/fallback (keep
stock or rebuild — **clean DMM rebuild is a flagged fun-fix**: the stock DMM
image emits 12-byte USART2 frames — BCD digits [2-6] (cross-byte nibble
pairs), status flags [7] (AC/auto-range/overload/polarity), range info
[10-11] BE16 — per OpenScope's FPGA_PROTOCOL_COMPLETE.md; OpenScope's decoder
has corner-case bugs, e.g. PR #101 megaohm tenth-value. A rebuilt M0 defines
the format BY FIAT on both sides (MCU firmware is editable), is a tiny design
(96 Kbit user flash fits it easily), and reuses the decoded ADC front-end
(M33/M34). No DSP blocks needed — DMM math runs at ~9600-baud update rates),
M1 stock-compatible scope (S2–S4 target, byte-compatible protocol), M2
scope+triggers (free-LUT features), M3 high-rate specialty (gated by S0/D1/
S1b; may fold BSRAM_1/2 per D4), M4 debug/test-pattern mode (spare ODDR/OBUF
capacity).

## 5. Staged implementation plan

| Stage | Goal | Verification gate |
|---|---|---|
| **S0** | Hardware/pinout verification (D5 bundle) | completed pin map; ADC clock frequency measured |
| **S1** | Open toolchain end-to-end on real board: blinky extended to real pins; load via MCU-stream path (and/or JTAG); check security/CRC header handling for custom images | custom image observable on board; load path documented |
| **S1b** | nextpnr rPLL place/route/config on GW1N-2 — **partially done (M39/M40)**: running binary lacks PLL bel (rebuild recipe logged); pack-side blocked then root-caused → native ttyp-88 table found in Education .fse; stock config decoded+round-tripped | remaining: gowin_pack shortval[88] write path (validate = repack stock config, byte-diff); nextpnr rebuild or hand-placed JSON; H-FREQ-SEM via S0 bench |
| **S2** | Receiver + command decoder in RTL (M28 spec) | logic-analyzer capture vs stock protocol; arm sequence reproduces M34 window behavior in sim |
| **S3** | Capture path: IDDRC front-end + BSRAM_0/3 rate-crossing + window CDC FSM (clean RTL) | m_capture-style sim; bench loopback (sig-gen into ADC path or ADC sim) |
| **S4** | Readback: read-mux + SO serializer + OEN gating, MCU-compatible | MCU reads samples; byte-compare vs stock capture |
| **S5** | Enhancements (David's feature goals): triggers/comparators in free LUT headroom; buffering per D4 | per-feature sims + bench |
| **S6** | Hardening: timing review, header/CRC policy, flash-vs-SRAM strategy, **fallback image** (dual-bitstream model: keep a known-good image recoverable) | full-system regression on bench |

Every stage: regression = unpack-diff + sim harnesses (m_simchain/m_capture
patterns) + the tools in §7.

## 6. Open-items register

| Item | Status | Resolution path |
|---|---|---|
| H-PLL-OSC (M32): dedicated input + defaults | **corrected (M40)**: dedicated-input selection FUSE-PROVEN (INSEL=CLKIN0 @ tile (1,0)); "defaults" half falsified — dividers/pump explicitly programmed | closed as corrected; freq semantics → H-FREQ-SEM |
| Stock PLL config decoded (M40) | **done**: INSEL=CLKIN0, IDIV÷1, FBDIV×2, FBSEL=CLKFB3, DIVA=10/DIVB=8/DIVC=4/DIVD=4, ICPSEL=50/LPR=26/FLDCOUNT=16; round-trip exact | tools/m40_pll_tile10.py |
| H-FREQ-SEM: divider semantics + CLKIN0 rate | **[H]** open (M40): ×2-from-25MHz gives implausibly low VCO under naive reading | UG286-family docs; S0 bench Saleae (prediction targets both sides); M33 write≥read-rate constraint |
| ttyp-88 attr write path in gowin_pack | queued (D1(b) mechanism) | extend RPLL branch to shortval[88]; validate = repack stock config → byte-diff vs stock (1,0) region |
| nextpnr GW1N-2 rebuild w/ PLL bel | queued (M39 §1 recipe) | libboost1.83-dev (Ubuntu archive) → regenerate chipdb bba/bin → relink; or keep hand-placed JSON (sufficient near-term) |
| DIVA-D ↔ physical outputs (F4/F5/F6/F7) | open (M40) | cross-ref M33 consumers (F5→GB20, F6→GB50, F4→GB60); bench rate-fingerprint |
| H-TRIM-REQUIRED: vendor always-on trim bits at (0,0) not reproduced by apicula pack (M40-add2) | **[H]** open | S3 bench: does the part run stable without them?; vendor docs if obtainable |
| rPLL power-on default dividers | moot for stock (config known); relevant only if custom build leaves attrs unset | vendor docs / explicit-config policy |
| H1/H2 dcs bank assignment (M25/M26) | **[H]**, H1 strongly supported | bench gated-clock experiment; full-DB oracle |
| UNK167 bit-proof (M31) | blocked (dedicated SSPI pins) | cosmetic — CSN role established |
| LB11 CDC root (M34) | **[H]** | LW tap-fuse decode (M27 layer) |
| MUX2 read-mux tree (M34/M12) | queued | tree decode; needed only if readback format changes |
| Oscillator pin vs package table (M26) | open | S0 hardware verification |
| Top-edge bus role (doc07) | **[H]** | MCU project (David) |
| BSRAM_1/2 role: MCU-staging vs DMM/secondary | **[H]** conflict | MCU project + MUX2 tree |
| FF capacity + headroom | **resolved (M36)**: chipdb bel census = 2304 LUT / 1728 FF / 1728 ALU slots; doc-07 capacity right, usage wrong (missed 493 DFFSE); doc-00's "2304 FF" datasheet quote superseded for placeability | — |
| doc07 IDDRC count (30) vs census (15) | census authoritative | noted |

## 7. Tool map (verification toolkit)

| Purpose | Tool |
|---|---|
| FSM extract/verify (receiver) | tools/m28_fsm.py (extract/trace/verify; M28_CSN_GATE/M28_TRACE hooks) |
| PLL attr decode + census | tools/m32_pll_attrs.py |
| BSRAM control map + pip census | tools/m33_bsram_ctrl.py (map/pips) |
| Window cones + DO census | tools/m34_window_cones.py (cone/dob/all) |
| Chain-driven sim (SCLK→flops, zero forcing) | tools/m_simchain.py |
| Capture-path sim + BSRAM dumps | tools/m_capture.py (+ work/stock/bsram_alias_map.json) |
| Oracle synth + bit diff | tools/fuzz.py, tools/m27_lw_diff.py, tools/bin2fs.py |
| LW location probes | tools/m31_csn_lw.py |
| Round-trip seed (yosys→nextpnr→pack→unpack) | tools/roundtrip/gw1n2-example/ |
| Oracle env (headless gw_sh) | tools/gowin-env.sh |

## 8. Risks

- **R1** ADC clock frequency unknown → capture-rate plan may shift after S0.
  Mitigation: S1/S2 are PLL-agnostic.
- **R2** Open-toolchain GW1N-2 gaps (nextpnr PLL config? pinout completeness
  for IOL5?) — Mitigation: staged plan; vendor .dat package-data extraction.
- **R3** MCU protocol coupling — readback format must match stock until MCU
  firmware changes land. Mitigation: D3 phased.
- **R4** BSRAM maxed — buffering headroom constrained. Mitigation: D4 folds.
- **R5** Custom-image load behavior (stock header has security+CRC SET; doc07
  showed the MCU reconfig path is the fragile part of "scope mode"). Mitigation:
  S1 early, fallback image per S6.
- **R6** FF/register headroom is ~18% free (1416/1728 incl. latches — capacity
  resolved via chipdb bel census, M36; doc-07's "~49% free" was utilization-wrong).
  Mitigation: S5 feature scoping budgets registers tightly (LUT-heavy trigger
  structures, enable-reuse); LUT (~55%) + ALU (~89%) are the main budgets.

## 9. Improvement menu (S5 scoping input, M36 discussion)

Feasibility against the resolved headroom (LUT ~55% free, registers ~18% free,
ALU ~89% free, BSRAM maxed, no hardware DSP):

| Improvement | Resources | Protocol impact | Notes |
|---|---|---|---|
| Trigger bank (level/edge/window/pulse-width, prog. position, single/normal/auto) | LUT comparators + modest FF | none (hooks window-FSM CE gating, M33/M34) | the flagship free-headroom feature; R13C20 OBUF may already be a board trigger line (S0 probe) |
| Pre/post-trigger positioning | control logic only | none if readback format kept | re-control existing BSRAMs as circular buffers w/ trigger-point offset; no new memory |
| Protocol-decode triggers (UART/I2C/SPI) | pure LUT/FF | none | easy headroom-wise |
| Glitch capture | fast-domain comparators | none | front-end bandwidth permitting |
| Sample-rate uplift | PLL config (D1/S1b) | none | biggest potential win; gated by S0 ADC-clock measurement |
| Channel math (A±B, zoom) | LUT math or MCU-side | MCU-side = compatible; FPGA-side needs MUX2 tree + MCU coordination | no DSP blocks — heavy math stays MCU-side (D3 phasing) |
| Deeper capture memory | — | — | constrained: BSRAM maxed; D4 folding is the only lever |
| Trigger-out / test-pattern outputs | spare OBUF/ODDR slots | none | bond-out unknown → S0; only 3 live outputs today |
