# 06 — Progress log

## 2026-06-13 — Environment up + GW1N-2 recognized & unpacking (M0 ✅, M1 ✅)

Went from "GW1N-2 unrecognized" to "a real GW1N-2 bitstream unpacks through Apicula"
in one session. All work runs on **mars** (`david@mars.local`); see
`docs/01-environment-setup.md`, `docs/05-needs-david.md`, and the project memories.

### Environment (M0)
- Gowin EDA **Education V1.9.11.03** installed at `~/gowin/V1.9.11.03_Education`
  (license-free). Standard edition needs a license — avoided.
- Headless `gw_sh` works with: `QT_QPA_PLATFORM=offscreen` +
  `LD_PRELOAD=<system libfreetype>` (bundled 2019 libs are too old for Ubuntu 24.04).
  Codified in `tools/gowin-env.sh`; `apycula/codegen.py` patched to honor
  `$GOWIN_LD_PRELOAD`.
- Apicula editable-installed; OSS-CAD-Suite fetched to `tools/oss-cad-suite`.
- GW1NZ-1 chipdb rebuilt from scratch: 34/36 Device fields identical to the official
  PyPI build → toolchain + parsers proven against this vendor version.

### The key discovery
The GW1N-2 die is sold license-free in Education only as **GW1N-1P5C** (same silicon
— shared `.fse` family). **Verified**: synthesizing for `GW1N-UV1P5QN48XFC7/I6` emits
device-ID `06 00 00 00 01 20 68 1b` = **IDCODE 0x0120681B**, exactly the scope's.
So we drive the oracle as GW1N-1P5C and label the Apicula device `GW1N-2`.

The real reason GW1N-2 was never finished upstream: its `.dat` is **partType 1**,
which `dat_parser.py` explicitly rejected. Reverse-engineered: partType-1 files
(538638 B) are byte-identical to partType-0 (505000 B) in the fixed-offset region
parsed by Apicula, and only *append* a ~33 KB extended table at `0x7b4a8`. Treating
partType 1 like partType 0 parses the grid/IO/logic cleanly (asserts all pass).

### Changes (7 files, ~52 lines — see `tools/patches/0000-gw1n2-bringup-ALL.patch`)
- `bslib.py` — recognize IDCODE 0x0120681B.
- `chipdb_builder.py` — `DEVICE_PARAMS['GW1N-2']` (device=GW1N-1P5C, pkg=QFN48XF,
  pn=GW1N-UV1P5QN48XFC7/I6), `_chip_id['GW1N-2']`, GSR at db[0,0]/C4, Makefile target.
- `dat_parser.py` — accept partType 1 (parse as partType 0; extended table TBD).
- `chipdb.py` — `json_pinout`/`get_pins` for GW1N-1P5C; OSCO osc stub; non-fatal
  unknown-IO-cfg for GW1N-2.
- `gowin_unpack.py` — `_packages['GW1N-2']='QFN48XF'`.
- `codegen.py` — `$GOWIN_LD_PRELOAD` override for headless gw_sh.

### Result (M1 validation)
`make apycula/GW1N-2.msgpack.xz` builds a chipdb matching the datasheet
(2304 LUT4 / 4 BSRAM / no DSP / 136 IOB). A real AND-gate bitstream
`gowin_unpack -d GW1N-2`s cleanly, recovering the LUT4 (`INIT=16'ha0a0`) and IO buffers.

### Open items / next (M2+)
- **M2 (next): DFF/LUT config bits.** A FF-less design unpacks with ~1726 spurious
  `DFFSE` — DFF mode/config bit positions need diff-fuzzing to confirm/correct.
- Map the 10 `UNKNOWN_CFG_*` special-pin IO config codes (e.g. code 45 @ IOR3A).
- Parse the partType-1 extended table at `0x7b4a8`; map the OSCO oscillator ports
  and the PLL (M4).
- Run the M0 blinky round-trip through yosys + nextpnr-himbaechel.

### How to reproduce on mars
```bash
cd ~/gw1n2-apicula/tools/apicula && source .venv/bin/activate && source ../gowin-env.sh
make apycula/GW1N-2.msgpack.xz            # build the chipdb
# synth a design for GW1N-UV1P5QN48XFC7/I6 with gw_sh, then:
python3 -m apycula.gowin_unpack -d GW1N-2 <design>.fs -o out.v
```

## 2026-06-13 (cont.) — M2 started: LUT4 truth-table fuses verified ✅

Built a diff-fuzzing harness (`tools/fuzz.py`) and confirmed the GW1N-2 LUT logic
config bits are correct.

- **DFF "noise" is not a bug.** The known-good GW1NZ-1 unpacks a FF-less AND gate with
  862 `DFFSE` (≈ its DFF count); GW1N-2 shows 1726 (≈ its DFF count). `gowin_unpack`
  emits a DFF bel per CLS for *every* device — GW1N-2 decodes identically to a
  supported part. De-risks M2.
- **LUT4 fuses fully mapped & verified** (`tools/m2_lut_full.py`). Single-bit
  diff-fuzzing of a single LUT4 (INIT base 0x6996): each of the 16 INIT bits flips
  **exactly one** bitstream fuse, all in one tile (rows 410–411, cols 76–83), control
  run = 0 diffs (deterministic flow). `gowin_unpack` recovers the exact (physical)
  truth table every time. Recovered INIT differs from the source INIT only by a
  consistent input-pin permutation (PnR assigns a,b,c,d→I0..I3 in a permuted order);
  the logical→physical bit map is a clean bijection — i.e. the LUT bits are read 100%
  correctly. So LUT truth-table support for GW1N-2 is **confirmed**, not just plausible.

### M2 remaining
- DFF config bits (clock enable, set/reset polarity, sync/async) — same diff-fuzz
  method on registered designs. Then M3 routing.

## 2026-06-13 (cont.) — M2 DFF config bits checked ✅ (M2 substantially done)

- **DFF config fuses are present and cleanly locatable by diff-fuzz**
  (`tools/m2_dff.py`). Same single-DFF design, vary one attribute, diff bitstreams:
  - `DFF` vs `DFFN` (clock edge): **exactly 1 fuse** flips, at (398,1).
  - `DFF` vs `DFFC` (async clear): 8 fuses, clustered in the FF tile (rows 394–411).
- **No GW1N-2-specific DFF decode gap.** `gowin_unpack` emits a structural `DFFSE`
  for *every* CLS on GW1N-2 (1728) — but the known-good **GW1NZ-1 does the same**
  (864 `DFFSE`, a `DFFC` design decodes identically). So GW1N-2 DFFs behave exactly
  like the reference device; the DFF primitive support is inherited correctly from the
  shared family code. (`tools/m2_dff_cmp.py`.)
- **M2 status:** LUT4 truth-table fuses fully mapped & verified read-correct; DFF
  config fuses located and confirmed at parity with the reference device. The deepest
  per-mode DFF validation (and a full LUT+DFF *pack→unpack* round-trip) needs the
  gowin_pack/routing side, which comes with **M3 (routing)** — the next milestone.

## 2026-06-13 (cont.) — M3 routing decode validated ✅ (reference parity)

**Key realization:** GW1N-2 routing is **not** a from-scratch fuzz job. The pip
fuse maps come straight from the GW1N-1P5C vendor `.fse` that Apicula's
`fse_pips()`/`fse_clock_pips()` already parse — and they are fully populated in our
chipdb: **97,916 pip dest↔src options + 3,440 clock-pip options** across all 37 tile
types. So M3 = *validate that gowin_unpack decodes that routing correctly*, not
reverse-engineer it.

**Method — route-sensitivity diff-fuzzing** (`tools/m3_routing.py`). A static
connectivity graph can't fully resolve Apicula's netlist because inter-tile wires go
through the node/alias system (a leading backtick, e.g.
`assign R12C2_A0 = `R12C1_E11;`). So instead: keep one LUT4 fixed, move the output
pad to many far pins, and confirm both the bitstream and the decode track the change.

- **Complete inter-tile routes decoded to the correct OBUF.** Of the placements
  whose route is expressible as plain assigns, **5/5 traced routes on GW1N-2 are
  distinct and complete**, each ending at the right output buffer — reaching both the
  north edge (R1) and south edge (R19), e.g. pin 40:
  `R12C2_F0 → W80 → R12C7_E81 → R12C15_N22 → R10C15_N81 → R2C15_N10 → R1C15_B5`.
- **Fuse↔readback fidelity.** Moving the output pad changes **34–64 routing-fuse
  bits**; the **control (same placement synth'd twice) = 0 bits** (deterministic);
  and the decoded route changes correspondingly. So pip read-back tracks the actual
  bitstream.
- **Reference parity.** The known-good **GW1NZ-1** shows the identical mechanism
  (some routes assign-traceable, the rest via node aliases; control = 0). GW1N-2
  routing decode behaves exactly like a supported device.

The "NO PATH" placements are a limitation of the static tracer (the last hop is a
node alias it doesn't resolve), not a GW1N-2 decode defect — they occur identically
on GW1NZ-1.

### M3 status & what's left
- **Routing *read* path validated** for GW1N-2 (inter-tile pips + correct OBUF
  delivery + deterministic fuse mapping, at reference parity).
- Still open (and now mostly *generic* Apicula work, not GW1N-2-specific): the full
  `nextpnr-himbaechel` round-trip (M0 blinky pack→route→bitstream→unpack), which is
  the ultimate end-to-end proof; clock-spine/global routing deep-dive; and the
  earlier deferred items (10 `UNKNOWN_CFG_*` IO codes, OSCO ports, partType-1
  extended table / PLL → M4).

## 2026-06-13 (cont.) — END-TO-END ROUND-TRIP WORKS ✅ (M0 round-trip + stretch goal)

**We authored our own GW1N-2 bitstream and read it back faithfully.** Full chain:
`yosys synth_gowin → nextpnr-himbaechel → apycula gowin_pack → .fs → gowin_unpack`,
all on mars. This is the *write* path, not just unpacking the vendor stream — it
closes the M0 round-trip goal and substantially reaches the project's stretch goal.

### How the nextpnr side was stood up (all on mars, lives outside the apicula repo)
nextpnr-himbaechel loads a per-device `chipdb-<dev>.bin`; oss-cad-suite ships none for
GW1N-2. The himbaechel Gowin chipdb is **generated from our Apicula chipdb** by a
script in the *nextpnr source tree* (not the binary distro). Steps:
1. Cloned `YosysHQ/nextpnr` at the exact commit of the installed binary
   (`32324500`, = `nextpnr-0.10-77-g32324500`) → `tools/nextpnr/`.
2. Built `bbasm` standalone (`g++ -std=c++17 bba/main.cc -lboost_program_options`;
   `apt install libboost-program-options-dev`). cmake isn't on mars — not needed.
3. Patched `himbaechel/uarch/gowin/gowin_arch_gen.py` for GW1N-2
   (`tools/patches/np_gowin_gw1n2.py`, idempotent): (a) skip the PLL bel when absent
   (our chipdb has no `RPLLA` — PLL is in the unparsed partType-1 table, M4); (b) add
   `GW1N-2` to the `simple_io` device set (mirrors GW1NZ-1 / the 1P5 die).
4. `gowin_arch_gen.py -d GW1N-2 -o chipdb-GW1N-2.bba` → `bbasm --le` →
   `chipdb-GW1N-2.bin` (6.65 MB), installed into
   `oss-cad-suite/share/nextpnr/himbaechel/gowin/`.

**Device→family gotcha:** the *compiled* binary's regex maps partnumber
`GW1N-UV1P5…` → family `GW1N-1` (the "1" of "1P5") and would load the wrong chipdb.
Override with **`--vopt family=GW1N-2`** to force our chipdb. The package
(`GW1N-UV1P5QN48XF`) is parsed from the partnumber and matched inside the chipdb.

### Result (`tools/roundtrip/`, design = registered AND `r <= a & b`)
- nextpnr placed+routed cleanly on `chipdb-GW1N-2.bin` (1 benign warning: clock fell
  back from dedicated to general routing).
- `gowin_pack -d GW1N-2` emitted `top.fs` — a **well-formed GW1N-2 bitstream**: sync
  word `0xA5C3`, device-ID command `0x06000000` + IDCODE **`0x0120681B`**.
- `gowin_unpack -d GW1N-2` reads it back with faithful logic:
  - `LUT4 INIT = 0x8888` == `AND(I0,I1)` (a&b),
  - `DFFE.D = LUT.F0` (register captures the AND result), `.CLK = CLK0` (clk),
  - `OBUF` driven (via routing) from the DFF Q → output `q`.
  (The 2nd `DFFE` is the unused CLS half — the same structural-DFF artifact noted in
  M2, not a real cell.)

### Repro on mars
```bash
cd ~/gw1n2-apicula/tools/apicula && source .venv/bin/activate
bash ~/gw1n2-apicula/tools/roundtrip/run.sh   # yosys→nextpnr→pack→unpack
# regenerate the himbaechel chipdb if the apicula chipdb changes:
python3 /tmp/np_gowin_gw1n2.py tools/nextpnr/himbaechel/uarch/gowin/gowin_arch_gen.py
python3 tools/nextpnr/himbaechel/uarch/gowin/gowin_arch_gen.py -d GW1N-2 -o /tmp/chipdb-GW1N-2.bba
tools/nextpnr/bba/bbasm --le /tmp/chipdb-GW1N-2.bba \
  tools/oss-cad-suite/share/nextpnr/himbaechel/gowin/chipdb-GW1N-2.bin
```

### What this does and doesn't prove
- ✅ Logic (LUT), registers (DFF), IO, and inter-tile routing all round-trip through
  both the read and write paths — strong, independent confirmation of M1/M2/M3.
- ⏳ Not yet verified on **physical hardware** (the scope FPGA — Needs David).
- ⏳ PLL / BRAM / DSP not exercised (PLL bel skipped in the generator → M4); clock
  used general routing, not the dedicated global tree (worth a later look).

## 2026-06-13 (cont.) — M4 hard blocks: BRAM decodes ✅, PLL present (portmap partial)

### BRAM (M4b) ✅
BRAM was **already structurally present** in the chipdb — `fse_bram()` is created via
`get_tile_types_by_func(...,'B')` with no device gate, so our GW1N-2 chipdb has the
BSRAM bel (tile type 39) + 8 BSRAM_AUX (40,41,80–85). Validated the *decode*
(`tools/m4_bram.py`): synth a 256×8 single-port RAM with the Gowin oracle →
`gowin_unpack -d GW1N-2` recovers a **`BSRAM` primitive with DO0–DO7 wired to
fabric**. That's the decode M5 (scope bitstream) needs. (Deeper init-content
round-trip is a later follow-up; structural read works.)

### PLL (M4a) — bel + config present, portmap partial
`fse_pll()` had no GW1N-2 case → no RPLLA bel. Added one: **GW1N-2 PLL = tile type
50** (the GW1N-1P5C die; cf. 88 for GW1N-1/GW1NZ-1). With that, the chipdb builds an
`RPLLA` bel with its config fuses.

**But the PLL portmap is a real vendor-data quirk:** for GW1N-1P5C the base-region
`.dat` `PllIn`/`PllOut` are **all -1** (vs GW1NZ-1 where they're populated). The real
PLL wire map lives in the **partType-1 extended table at `0x7b4a8`** — the same place
the GW5A series keeps it (`read_5Astuff`). Confirmed: the extended region (~`RS+0x8a`)
contains the rPLL-family wire-index pattern (`…29,2,6,10,14,18,22,26,30,3,7,11,…`),
matching GW1NZ-1's `PllIn` fingerprint (`tools/m4_pll_scan.py`). Pinning the exact
field offsets reliably needs the EDA oracle (a wrong portmap is worse than none), so:
- Guarded the `-1` entries in `dat_portmap` so the build is robust and RPLLA exists
  with config fuses (PLL is config-decodable; routing partial).
- Full extended-table PLL portmap decode = **M4a follow-up** (located, not finished).

CLKIN maps fine (`PllClkin[1] = (124,0)`), so the dedicated PLL clock input is known.

### Changes (apicula)
- `chipdb.py` `fse_pll()`: GW1N-2 case (ttyp 50 → RPLLA).
- `chipdb.py` `dat_portmap()`: skip `-1` PLL port entries (GW1N-2 base PllIn/PllOut
  are all -1; real map is in the extended table).

### Status vs M4 goal
- BRAM config/decode: ✅ (structural read validated).
- PLL: bel + config ✅; portmap ⏳ (extended-table decode located, follow-up).
- DSP: N/A — GW1N-2 has no DSP.
- This is **enough to attempt M5** (unpack the real scope bitstream) — BRAM and the
  fabric all decode; an incomplete PLL portmap affects PLL *routing* reporting, not
  whether the stream unpacks.

## 2026-06-13 (cont.) — 🎯 M5: THE REAL SCOPE BITSTREAM UNPACKS (project goal)

Unpacked the **stock FNIRSI 2C53T bitstream** (`reference/scope_bitstream_2c53t_v120.bin`,
115638 B, sha256 `5a0e7338…`) into a GW1N-2 fabric netlist. **Project headline goal hit.**

### binary → .fs converter (`tools/bin2fs.py`)
gowin_unpack reads ASCII `.fs`; the scope ships raw `.bin`. A `.fs` is just the
bitstream bytes rendered MSB-first as `0/1` with a newline at every command/frame
boundary (see `bslib.write_bitstream`); the `.bin` is the same bytes with no
newlines. So the converter re-inserts boundaries using the chipdb's command lengths:
- header = the 10 `db.cmd_hdr` commands (lengths 20,2,2,8,8,8,4,8,4,4 = **68 B**),
- **722 frames × 160 B** each (152 data + 2 CRC + 6×0xff pad) = 115520 B,
- footer = the 6 `db.cmd_ftr` commands (= **50 B**).
68 + 115520 + 50 = **115638 = file size, exactly.** Frame count (722) is read from
the `3b8002d2` command; the stream is uncompressed (0x10 bit 13 clear).

### Validation — clean unpack + plausibility ✅
`gowin_unpack -d GW1N-2 scope.fs` exits 0. **Every per-frame CRC-16 assert passes**,
which independently proves the conversion is byte-correct. The recovered netlist
(`tools/m5/scope_unpacked.v`, 2.18 MB) is unmistakably the real scope design:
- **847 LUT4** (real INITs: 00ff, ff00, …), **879 real DFFs** (DFFE/DFFCE/DFFRE/DFFPE),
- **192 ALU** (arithmetic — sample counters/accumulators),
- **4 BSRAM** — *exactly* the GW1N-2's 4 block RAMs, all used (sample buffers; M4 decode),
- **15 IDDRC + 1 ODDRC + DLCE/DLE** — DDR I/O + delay cells (the high-speed ADC front-end),
- **2 RAM16SDP4** distributed RAM, **59 IO buffers**, **37,226 routing assigns**, 1047 defparams.
(493 `DFFSE` are the known structural-DFF artifact, not real cells.)

### The one caveat — PLL (expected)
The scope **uses the PLL** (unpack prints `Unknown attr name for table: PLL
code:107/108` — real PLL config fuses are set), but it isn't emitted as a full
`RPLLA` instance because GW1N-2 PLL support is partial (portmap + attr codes
107/108 live in the partType-1 extended table — the **M4a follow-up**). Everything
else decodes cleanly; the PLL gap does not block the unpack.

### Repro (on mars)
```bash
cd ~/gw1n2-apicula/tools/apicula && source .venv/bin/activate
python3 ~/gw1n2-apicula/tools/bin2fs.py ~/m5/scope_bitstream_2c53t_v120.bin ~/m5/scope.fs -d GW1N-2
python3 -m apycula.gowin_unpack -d GW1N-2 ~/m5/scope.fs -o ~/m5/scope_unpacked.v
```

## 2026-06-13 (cont.) — M4a PLL located + M6 contribution prepped

### M4a PLL — both sub-problems located (need the EDA oracle to finalize)
Tried to finish PLL support. Found the GW1N-2 PLL = **tile type 50** and added the
`fse_pll` case + RPLLA bel. But two real gaps remain, both now precisely located:
1. **Portmap**: GW1N-1P5C's base `.dat` PllIn/PllOut are all -1; the real map is in
   the partType-1 extended table at `0x7b4a8`. Dumped it (`tools/m4_pll_dump.py`):
   `PllIn[0:18]` at `RS+0x0` matches GW1NZ-1 **exactly**; `PllOut` values (34,39,36,
   37,38) at `RS+0xc8`. It's the **GW5A-style expanded layout** (cf.
   `dat_parser.read_5Astuff`) relocated to the table head — not the simple base block.
   Pinning exact field boundaries needs the oracle (synth an rPLL, check wire usage).
2. **Attr codes**: the M5 scope unpack warns `Unknown attr name for table: PLL
   code:107/108` — `gowin_unpack.get_attr_name()` can't find those in the `attrids`
   PLL table. Needs mapping.
Kept the build robust (RPLLA bel + config; `-1` guard in `dat_portmap`). Neither gap
blocks M5. Tracked as the M4a follow-up.

### M6 — contribution prepared (submission is David's)
Consolidated **all** M1–M5 apicula changes into one reviewable diff:
`tools/patches/gw1n2-support.patch` (7 files: bslib, chipdb, chipdb_builder,
dat_parser, gowin_unpack, codegen, Makefile; ~65 insertions) + the nextpnr-side
`tools/patches/nextpnr-gw1n2-gen.patch`. Wrote a staged-PR plan
(`docs/04-contributing.md` → "GW1N-2 staging plan"): PR1 partType-1 `.dat` (most
valuable standalone — unblocks the whole 1P5/2/2B family), PR2 device recognition +
chipdb build, PR3 pinout/IO/OSC, PR4 PLL (hold until M4a done), plus the nextpnr
repo changes (CMakeLists device list + `gowin.cc` family regex). Refreshed
`docs/05-needs-david.md`: build blockers resolved; only PR submission + optional
hardware verification remain human-only.

## 2026-06-13 (cont.) — M4a PLL: thoroughly investigated → blocked on environment

Attempted full PLL decode. Hit a genuine hard wall and reverted to the clean M4
checkpoint (net code change = 0). The findings, so the next person doesn't re-tread:

1. **No write-path oracle.** Gowin EDA refuses to synthesize an rPLL for the only
   license-free GW1N-2 proxy: `ERROR (EX0312): There is no rPLL resource in current
   device` for `GW1N-1P5C`. So we cannot generate a known-good PLL bitstream to
   validate any portmap/location/attr hypothesis.
2. **The one real sample (scope) doesn't help enough.** GW1N-2's PLL bel resolves to
   grid `(0,0)` (ttyp 50), but the scope's PLL clock rides `TRPLL0CLK*` spine wires
   (named for top-right), and the `(0,0)` tile in the scope carries only PLL
   calibration bits (attr codes **107/108** — internal regulator trims, sitting
   between `PLLREG0`=106 and `A_IDIV_SEL`=109 in `attrids.pll_attrids`). No active
   rPLL instance emits there.
3. **Portmap located, not cracked.** Base `.dat` PllIn/PllOut are all -1; the real
   map is in the partType-1 extended table at `0x7b4a8`, in the **GW5A-style expanded
   layout** (PllIn[0:18] at `RS+0x0` byte-matches GW1NZ-1; PllOut values at `RS+0xc8`).
   Tools: `m4_pll_dump.py`, `m4_pll_fp.py`, `m4_pll_oracle.py`.

Tried reusing GW1NZ-1's portmap + a derived `_pll_loc` — but with no oracle and no
instance emitting, that's shipping unvalidated guesses, so it was reverted.

**Conclusion:** full PLL support needs **real GW1N-2 vendor data (Standard-edition
license)** or multi-bitstream RE — it is *not* completable with the Education proxy.
It does **not** block M5 (the scope unpacks cleanly; the PLL is the one unmodeled
block). Code remains at the M4 checkpoint: RPLLA bel + config present, portmap
deferred, build robust.

## 2026-06-13 (cont.) — M6 turnkey: staged PRs + validated example

Made the upstream contribution submission-ready (submission itself stays David's):
- **Split** the consolidated diff into staged per-PR patches in
  `tools/patches/staged/` — PR1 partType-1 `.dat`, PR2 recognize+build, PR3
  pinout/IO/OSC. The blocked rPLL hunks and the local `codegen.py` aid are split out
  (`HELD-*`, `LOCAL-*`) and excluded from submission.
- **Validated the contribution set**: applying PR1+PR2+PR3 to a *clean* apicula tree
  builds the GW1N-2 chipdb and unpacks the real scope bitstream cleanly (847 LUT4 /
  879 FF / 192 ALU / 4 BSRAM), with no PLL — proving the split is self-consistent.
- **PR text + tracking issue** drafted ready-to-paste in `docs/08-pr-drafts.md`.
- **Validated blinky example** (`tools/roundtrip/gw1n2-example/`): a counter→LED that
  round-trips yosys→nextpnr→gowin_pack→unpack on GW1N-2 (readback = 26 ALU + 34 DFFE
  + LED OBUF). Seed for upstream `examples/gw1n2/`; add with/after the nextpnr PR
  (CI builds examples through nextpnr).

## 2026-08-13 — M7 capture-path sim: full ADC→BSRAM datapath alive (`m_capture.py`)

Extended `m_simarm.py` into a capture-path harness (`tools/m_capture.py`:
wave/build/run/check) — fake ADC playback on the edge pads, arm sequence,
BSRAM dumps, geometry scoring. **Milestone: end-to-end capture of synthetic
stimulus through the stock netlist in sim** — playback → IDDRC front end →
fabric pipeline → BSRAM_0, 256 words = 512 samples, then engine halt (the
one-buffer-then-halt pathology reproduced under controlled stimulus; 512
matches stock's per-channel read size from the 2026-06-12 Saleae capture).

Getting there surfaced **two systematic gowin_unpack/model bugs** that have
silently degraded every sim to date:
1. **VCC-tied LSR nets** (760 of them = the "LSR unused" idiom) drive CLEAR /
   PRESET pins that cells_sim treats as active-high → every DFF/DL/IDDRC on an
   unused-LSR tile was **permanently reset** in sim (incl. the entire ADC front
   end: yosys IDDRC is additionally an EMPTY STUB with no behavior). Harness
   fix: behavioral IDDRC/ODDRC + force all VCC-tied LSRs low except BSRAM/RAM16
   ties (WREA=VCC is meaningful).
2. **BSRAM macro-internal pips are never emitted**: pins whose wire lives in
   the macro's 2nd/3rd tile get alias nets (`R10C2_BSRAMADA0C4`) with **no
   driver** — 8 of 14 write-address bits dangled at z. The chipdb's Himbaechel
   nodes hold the authoritative alias→(tile,wire) map (extracted to
   `m5/bsram_alias_map.json`); harness restores 436 connections as TB forces.
   Both are upstream-relevant (unpack-side; check before PR submission whether
   mainline shares the emission gap).

Geometry decoded from ramp + walking-one stimulus:
- 18-bit BSRAM word = one DDR sample pair; 9-bit lanes (`[17:9]` = first
  sample, `[8:0]` = second). Residual: best ramp continuity (55.8%) sits at
  `[17:10]`/`[8:1]` — lane bit0 semantics unresolved (parity bit? marker? TB
  timing artifact) — first item for next session.
- **ADC bus bit order: left-edge tiles top→bottom = D7→D0** (R6C1_IA=D7 …
  R17C1_IB=D0). Right edge (7 pads) assumed same convention, unverified.
- Write address counter is linear (stride 16 in raw ADA assembly), no
  bit-reversal — earlier "scrambled" appearance was pad-numbering convention.
- SPI arm-address decode remains **not simulable** (faked clock tree); harness
  bypasses via `+force_run` forcing the CH1 CEA gate pair
  (`R13C4_Q2`=run & ~`R13C3_Q2`=done; gate `R13C2_LUT4_3` INIT 0x3300).

Next: lane-bit0 resolution, CH2 (BSRAM_3) run-pair + right-edge bit order,
0x04/0x05 SPI readout path, then wire the Python waveform generator into
cocotb form (fpga_gateware_plan.md §5's three-leg stimulus set).

## 2026-08-13 (later) — M8: is the capture RATE programmable? (`m_timebase.py`)

Question posed by the osc bench plan (`docs/bench_plan_2026-08-14.md` "Step 0 —
PROVE THE MECHANISM"): our firmware sends FPGA commands `0x0F/0x10/0x11` with
**guessed** prescaler/period values, and nobody has ever confirmed that they
change the effective sample rate. Step 0 was written as a bench experiment;
it turns out the netlist answers it structurally, for zero bench time.

`m_timebase.py` walks three candidate mechanisms per sample BSRAM:

**(A) programmable ADC sample clock — REFUTED.** The design's single ODDR
(`R5C1_ODDRC_B`, left edge = ADC clock forward) has `D0=VCC, D1=VSS`: constant
data pins, i.e. **plain clock forwarding** of `R5C1_CLK1`←`GB50`. No fabric
divider generates the ADC clock; it is whatever the PLL emits.

**(B) programmable decimation — REFUTED, uniformly, on all four BSRAMs.**
- `WREA` is tied **VCC** on all four.
- Every address-counter clock-enable is tied **VCC** (CH1 8/8, CH2 8/8,
  BSRAM_1 10/10, BSRAM_2 10/10).
- `CEA` for the scope buffers is a bare arm gate: CH1 `R13C2_LUT4_3`
  INIT `0x3300` = `~I1 & I3` = run & ~done; CH2 `R11C17_LUT4_1` INIT `0x0f00`
  = `~I2 & I3`, same shape.
⇒ A sample pair is written on **every** capture clock and the address advances
on **every** clock. There is no counter, no comparator, no divisor register —
so nothing to program, from SPI or from anywhere else. (Note the discriminator
is the *constants*, not "does SPI reach the cone": SPI does reach it, via the
arm/run control, which is expected and proves nothing about rate. An earlier
version of this tool got that check backwards — same trap as the /2 reads.)

**(C) no fabric rate control ⇒ the timebase is NOT in the capture path.**

**(D) PLL blind spot, stated honestly.** 5 PLL routing assigns exist, *all
outputs* (`TRPLL0CLK0/1/2` → spines ⇒ **three distinct PLL clocks in use**);
**zero** fabric nets drive PLL inputs, so no dynamic-reconfiguration divider
select is visible. But the rPLL is not decoded by the GW1N-2 chipdb, so this
is weaker than (A)/(B) — absence of modelled input routing ≠ absence of
routing. Closing it properly wants the PLL fuzzing oracle (Gowin EDA is
installed now).

**New structural fact — the four BSRAMs are two different subsystems:**

| block | clock spine | CEA driver | addr counter |
|---|---|---|---|
| BSRAM_0 (CH1) | **GB20** | LUT `R13C2_LUT4_3` (run & ~done) | 8 bits, own |
| BSRAM_3 (CH2) | **GB20** | LUT `R11C17_LUT4_1` (same shape) | 8 bits, own |
| BSRAM_1 | **GB40** | flop `R12C7_DFFE_0` | **10 bits, SHARED** |
| BSRAM_2 | **GB40** | flop `R12C7_DFFE_0` (same) | **10 bits, SHARED** |

BSRAM_1+2 are a *pair*: same enable flop, same counter registers
(`R8C9_*`/`R8C10_*`/`R9C9_DFFE_5`), on a **different clock domain** from the
scope buffers. That is a second, deeper (10-bit address), differently-clocked
memory — not previously characterised (older notes guessed "DMM?"). Worth
identifying: a slower clock domain + deeper buffer is exactly the shape a
roll/slow-timebase path would have. Its data source needs the `m_datapath.py`
treatment (my quick cone here excludes nothing and blurs all four together —
do not trust its pad lists).

GB fanout census: GB70 157 sinks (control), GB00 57, GB20 47 (capture), GB10
32, GB40 17 (BSRAM_1/2), GB30 14, **GB50 only 2** (`R5C1_CLK1` = ADC clock
forward + `R1C20_CLK0`), GB60 1.

Next here: identify the BSRAM_1/2 subsystem (datapath trace, proper
high-fanout exclusion); PLL fuzzing oracle to close (D).

## 2026-08-13 (later still) — M9: identifying the BSRAM_1/2 subsystem

Follow-on to M8, which found the four BSRAMs are two subsystems. Question:
what ARE BSRAM_1/2? (Old notes only ever guessed "DMM?".)

**The discriminator that worked: IOL vs bare pad nets.** Each edge pad emits
two routing sources — `R6C1_Q6_IOL` (IBUF output → feeds the IDDRC) and the
bare `R6C1_Q6` (the pad's **direct / SDR** path into the fabric routing).
The bare net has no driver in the unpacked netlist — the *same* unpacker gap
class as the BSRAM macro pips, not a real disconnection. A depth-limited,
control-port-skipping data cone from each block's DIA bits separates cleanly:

| block | reaches | via | edge | clock | addr counter |
|---|---|---|---|---|---|
| BSRAM_0 | 8 pads | **`_IOL` only** (IDDR) | LEFT only | GB20 | 8 bits, own |
| BSRAM_3 | 7 pads | **`_IOL` only** (IDDR) | RIGHT only | GB20 | 8 bits, own |
| BSRAM_1 | 14 pads | **bare only** (SDR) | **BOTH** (L8/R6) | GB40 | 10 bits, SHARED |
| BSRAM_2 | 15 pads | **bare only** (SDR) | **BOTH** (L7/R8) | GB40 | 10 bits, SHARED |

So: the scope capture buffers are fed *exclusively* through the DDR path, one
channel each (this re-confirms the CH1/CH2 assignment on a sharper criterion).
**BSRAM_1/2 are fed from the same ADC pins through a completely separate,
non-DDR path**, see *both* channels, and sit behind many levels of
combinational logic (LUT trees across R4C6/R7C11/R7C13/R6C13/R9C6/R11C3/
R12C3/R12C5) rather than a direct sample capture — i.e. they store something
*computed* from both channels, not raw samples.

They share one enable flop (`R12C7_DFFE_0`) and one 10-bit address counter
(`R8C9_*`, `R8C10_*`, `R9C9_DFFE_5`) ⇒ the pair is **one 1024-word record**,
two blocks wide, not two independent memories.

**Genuine read-modify-write feedback (verified, not an artifact):**
`R10C5_B6` = `DIA8` and `R10C5_B7` = `DIA9` are driven by a routing *assign*
from `R10C5_F1`, which is BSRAM_1's own `DO1`. The memory's output routes back
into its own data input — accumulate-in-place.

**Readout:** forward-tracing any block's DO nets reaches the same two output
buffers — `R19C5_IOBUF_B` (SPI **SO**) and `R13C20_OBUF_A` (**DRDY**). All four
share one readout mux, so **the MCU can read BSRAM_1/2 too**, under some opcode
other than the known `0x04`/`0x05`.

**Leading hypothesis:** a both-channels, 1024-word, separately-clocked record
with accumulate-in-place = the shape of a **decimated / min-max peak-detect
roll buffer** for slow timebases. If so, the slow timebase IS in the fabric
after all — in a buffer this project has never read — which would be the
missing half of M8's "no rate control in the capture path".

**Refuted en route (both were mine, stated so they don't get re-derived):**
1. *"BSRAM_1 = CH1-slow, BSRAM_2 = CH2-slow."* The feeder flops' placement
   suggested it (BSRAM_1's at cols 4-5, BSRAM_2's at cols 14-16) but the data
   cone refutes it: both see both edges.
2. *"Port B is a read port on a third clock domain (GB30)."* NOT SAFE. Apicula
   emits all three port-naming families per block (`DI`/`DIA`/`DIB`, … — 210
   ports for BSRAM_1), so B-side pins may be inert mode aliases rather than a
   configured second port. `CLKB`→GB30 is suggestive (a distinct real spine,
   not a tie-off) but proving it needs the BSRAM **mode** bits decoded, which
   the chipdb does not currently give us. Unresolved.

**Decisive next test is on hardware, not here:** SPI read-opcode sweep. With
`guest-coldtrace` running, issue read opcodes beyond `0x03/0x04/0x05` and look
for one returning a long (>=1024-word) reply whose content tracks a slow input.
Not simulable — SPI address decode needs the real clock tree (the standing
harness caveat). Minutes on the existing rig.

## 2026-08-13 (later still) — M10: the clock tree, and a hole in M8 (`m_clocktree.py`)

**Headline: three of this design's six global clocks are GENERATED IN THE
FABRIC, and M8's "there is no capture-rate control" evidence was structurally
blind to that.**

M8 ruled out fabric rate control with three checks: `WREA` tied VCC on all four
BSRAMs, every address-counter clock-enable tied VCC (CH1 8/8, CH2 8/8,
BSRAM_1/2 10/10), and the design's single ODDR having constant data pins
(`D0=VCC/D1=VSS` = a plain clock forward, not a divider). **All three are still
true.** But all three sit on the *data / enable* side. A clock that is **gated
or divided in the fabric** changes the effective sample rate with `WREA` and
every `CE` still tied to VCC — so M8's evidence could not have detected it.
This is the project's recurring failure mode (the `/2` SPI reads, the floating
MISO, the SWD script's byte rotation): *a measurement used to rule out
something it was structurally blind to.* Logged as such, not as a small edit.

**The complete clock-source inventory (new — nobody had enumerated it).** Five
of the eighteen dedicated clock inputs in the chipdb are driven; with the two
PLL outputs that gives six sources, each driving one left-half and one
right-half spine:

| spine pair | dedicated input | source |
|---|---|---|
| SPINE16 / SPINE24 | BLBDCLK3 | **pad `R19C5_IA` = SPI SCLK** (external, from the MCU) |
| SPINE17 / SPINE25 | TRBDCLK1 | **`LUT4 R4C13_LUT4_1`**, INIT `0xfccc` = `I1 \| (I2 & I3)` |
| SPINE18 / SPINE26 | — | `TRPLL0CLK1` (PLL output 1) |
| SPINE19 / SPINE27 | BRBDCLK1 | **`DFFRE R16C17_DFFE_0`** (a flop output used as a clock) |
| SPINE20 / SPINE28 | TRBDCLK0 | **`LUT4 R4C13_LUT4_7`**, INIT `0xffc0` = `I3 \| (I1 & I2)` |
| SPINE21 / SPINE29 | — | `TRPLL0CLK2` (PLL output 2) |

`TLBDCLK2` (pad `R5C1_IA`, left edge, same tile as the ADC clock-out ODDR) is
driven but drives **no spine** — most likely the PLL reference input. `TRPLL0CLK0`
is unused.

**The two LUT clocks are a clock-gate pair, and their select inputs are
registered.** Both reduce to the same shape, `passthrough | (gate & enable)`,
and they share two of their three live inputs (`R5C13_LUT4_6`, `R5C12_LUT4_3`).
The cluster feeding them (`R4C13`, `R5C12`, `R5C13`) is fed by DFF outputs plus
**`GB70`** — the design's largest clock net by fanout (242 nets / 157 sinks).
So the structure is: *take GB70, qualify it with flip-flop state, re-inject the
results as two more global clocks.* That is what a programmable divider looks
like when it is built out of fabric rather than a hard primitive.

**What this does NOT yet establish.** Whether either fabric clock reaches the
*capture* BSRAMs. That needs the spine → `GB{n}0` index mapping, and it is
**not** resolvable from what we have:
- no `R*C*_GB{n}0` net has a driver in the netlist — the `GBOx -> GB{n}0` hop is
  hard wiring, not a pip, so `gowin_unpack` never emits it;
- the hop is described by `apycula._clock_data[device]['tap_start']`, which has
  **no `GW1N-2` entry** (the gap this repo's `gw1n2-support.patch` exists to
  fill);
- the column taps are decoded (`GT00 <- SPINE19` at cols 4,5,6,7,9 and
  `<- SPINE27` at cols 11,13,14,15,16,18) but the `GT10` taps resolve to
  `P37D`/`P47D`, which are undriven — another undecoded mux.

**Do not assume spine index mod 8 = GB index.** It is tempting (SPINE16..21 →
GB0..5) and it would immediately say "GB20 = capture = PLL output 1", but the
observed `GT00` taps all select a single spine, which that reading cannot
explain. Guessing here would be the third time this project has built on a
plausible unvalidated mapping. Two ways to settle it, both offline:
1. **Extend `gw1n2-support.patch` with GW1N-2 `tap_start` data**, derived the
   same way the other devices' entries were, then let apicula emit the nodes.
2. **Gowin EDA oracle** (installed on mars, `tools/gowin-env.sh`): build minimal
   designs that pin a known pad to a known global clock, pack, and diff the
   bitstreams to locate the clock-mux fuses — the `m4_pll_oracle.py` method.

**Bonus, and it may be worth more than the above:** SPI SCLK is on a global
spine. That is *why* the sim harness cannot decode SPI addresses — `m_simarm`
force-drives **every** GB tap from one common `clk`, which overwrites the SCLK
domain. It also says exactly how to fix it: drive the SCLK spine from the SCLK
pad in the testbench instead. If that works, the SPI address decode becomes
simulable, which would move the **read-opcode sweep** (M9's decisive test, and
osc bench plan Step 0b) and Stlkv's arm-address sweep off the bench entirely.
That fix is gated on the same spine → GB mapping.

Tool: `tools/m_clocktree.py` (chipdb load needs `msgspec` in a venv; the rest is
stdlib). It prints all four sections above and refuses to guess section 4.

## 2026-08-13 (night) — M11: spine → GB resolved; the gated clock is on BSRAM_1/2

Two tasks from M10, both done, and they turned out to be the same task.

### The mapping, pinned by anchors rather than assumed

M10 deliberately refused to guess spine → `GB{n}0` (the hop is hard wiring, no
`GW1N-2` entry in `apycula._clock_data`). It is now resolved without either the
Gowin oracle or a patch, by asking what each subsystem is clocked from and
checking that against what it must physically be:

- **A.** The SPI receiver lives in **`R16C9`** — `LUT4_3.I0` *is* the SI pad
  (`R19C18_Q6`, INIT `0xa0a0` = `SI & F6`), and `DFFE_0/1/2` are a 3-bit
  bit-counter with `LUT4_6` INIT `0x0001` as its zero-decode. Every flop there
  is clocked from **GB00**. A flop that samples SI can only be clocked by SCLK
  ⇒ **GB00 = SPINE16/24 = BLBDCLK3 = the SCLK pad.**
- **B.** All **15 IDDRC** (the ADC input registers) and `BSRAM_0`/`BSRAM_3`
  `CLKA` are on **GB20** ⇒ **GB20 = SPINE18/26 = TRPLL0CLK1.** The capture
  clock is a PLL output, as a sample clock must be.
- **C.** The ADC clock-forward ODDR (`R5C1_ODDRC_B`) is on **GB50** ⇒
  **GB50 = SPINE21/29 = TRPLL0CLK2.** Clock out to the ADC on one PLL output,
  sample the return on another — textbook source-synchronous.

A fourth check falls out, and it is the one that killed my earlier objection to
this mapping: `BRBDCLK1` is generated by `DFFRE R16C17_DFFE_0`, which is itself
clocked by **GB00 = SCLK**. So GB30 is an *SCLK-derived* clock and there is no
combinational loop — the objection was an artifact of not yet knowing GB00.

| GB | spine | source | clocks |
|---|---|---|---|
| GB00 | 16/24 | BLBDCLK3 = **SPI SCLK pad** | SPI receiver; generates GB30 |
| GB10 | 17/25 | TRBDCLK1 = `LUT4 R4C13_LUT4_1` | fabric clock gate |
| GB20 | 18/26 | **TRPLL0CLK1** | 15× IDDRC, BSRAM_0/3 `CLKA` |
| GB30 | 19/27 | BRBDCLK1 = `DFFRE R16C17_DFFE_0` | BSRAM_1/2 `CLKB` (read) |
| GB40 | 20/28 | TRBDCLK0 = `LUT4 R4C13_LUT4_7` | **BSRAM_1/2 `CLKA` (write)** |
| GB50 | 21/29 | **TRPLL0CLK2** | ADC clock-forward ODDR |
| GB60 | — | via `GT10 <- P47D` (undecoded) | 1 tap |
| GB70 | — | via `GT10 <- P37D/P47D` (undecoded) | BSRAM_0/3 `CLKB`, 85 taps |

Also recovered from the bitstream (present in the fuse decode, absent from the
emitted verilog): `P37B <- TLBDCLK2` and `P47B <- TLBDCLK2` — the pad `R5C1_IA`
that drives no spine — and `P46A <- TRPLL0CLK0`, so PLL output 0 *is* used.
GB60/GB70 come through the `GT10`/`P*D` mux whose input pip is not decoded;
that is the one piece still open.

### The convergence

**The scope capture BSRAMs are written on the raw PLL clock. BSRAM_1/2 are
written on a GATED FABRIC CLOCK (GB40 ← `LUT4 R4C13_LUT4_7`, `I3 | (I1 & I2)`).**

M8 concluded there was no rate control in the capture path and was right about
the path it examined; the rate control is on the *other* buffer — the one M9
independently identified as a both-channels, 1024-word, accumulate-in-place
record and flagged as the slow-timebase candidate. Two threads that started
from unrelated questions land on the same block.

The clock-gate cone (1231 cells) **contains the SI pad and the whole SPI
receiver** (`R16C8_*`, `R16C9_*` including the bit counter), so the gate is
SPI-reachable. Stated precisely: that is a **necessary** condition passing, not
a located register — a 1231-cell cone sweeps in generic control too. Which
register bit sets the divisor is the next question, and it is the payoff one.

### Task (2) — the sim fix — FAILED, and the reason matters more than the fix

`m_spidomain.py` sweeps all 8 GB indices, driving that index's taps from the
SCLK pad and the rest from `clk`, then performs the five real arm writes with
no `+force_arm`. **Result: the SPI bit-counter (`R16C9_Q0/1/2`) never advances,
in any candidate, including the correct one (GB00).** So M10's proposal —
"drive the SCLK spine from the SCLK pad and SPI address decode becomes
simulable" — **is refuted. It was my hypothesis and it was wrong.**

The reason: the counter's `CLEAR` is `R16C9_LSR0 → R16C9_LB21`, which **has no
driver**. A census says that is systemic — **2521 of 13871 cell input pins
(18%) reach no driver at all**, excluding GB taps:

| family | undriven pins | example |
|---|---|---|
| `F#` | 1272 | `R1C20_OBUF_A.I = R1C20_F4` |
| `LB#` | 500 | `R4C5_LUT4_6.I1 = R4C4_LB11` |
| `X#` | 151 | `R3C8_ALU_0.I2 = R3C8_X04` |
| `CIN#` | 88 | `R3C8_ALU_0.CIN = R3C8_CIN0` |
| `Q#` | 66 | `R4C6_LUT4_0.I3 = R6C1_Q6` |

So the harness's limit was never the clock forcing — it is netlist completeness,
the same gap class as the missing BSRAM pips that `bsram_alias_map.json` patches
around. **The read-opcode sweep therefore stays a bench test** (osc bench plan
Step 0b); do not re-derive the "just fix the clock" idea.

That census is probably the most useful thing here for anyone building on the
sim: every result from `m_simarm`/`m_capture` was obtained on a netlist where
~18% of cell inputs float, and the harness's `force`-everything approach masks
which of those mattered. Restoring the `LB`/`F`/`X`/`CIN` families the way the
BSRAM pips were restored is the general fix.

Tools: `m_clocktree.py` (sections 1-5), `m_spidomain.py` (build/sweep/run).

## 2026-08-15 — M12: the BSRAM_1/2 write-clock gate is a PROGRAMMABLE-RATE counter, and it is SPI-reachable

Driven by the osc-side "23x regime" question (osc
`analysis_v120/trigger_regime_findings_2026-08-14.md` Addendum 2): stock's
engine refreshes its read buffer at ~26-45/s with NO triggers while ours only
refreshes on a trigger (~2.7 kS/s fill), on byte-identical SPI/USART input.
Every MCU-side and wire-protocol hypothesis is now excluded on the bench
(guest-coldtrace-faithful, cold, quiet input), so the switch is inside the
fabric. M11 localized the only gated/slow storage to BSRAM_1/2 (write clock
GB40 ← `R4C13_LUT4_7`) but could not say WHICH bit sets the rate. M12 traces
that gate's driver cone with four new tools.

### Tools
- `m_regime.py` — recursive backward driver-tree of the GB40/GB10 gate LUTs,
  DRDY pad, and SPI-SO readout mux, with INIT equations, clk/ce annotated but
  not descended.
- `m_readmux.py` — forward dataflow from every BSRAM's DO nets to SPI SO;
  isolates the shared readout mux and classifies each merge-LUT input
  FAST(BSRAM_0/3) / SLOW(BSRAM_1/2) / SELECT.
- `m_countchk.py` — counter-vs-independent-state test on the GB40 gate's flop
  group (self-feedback + among-group D edges).
- `m_divider.py` / `m_gate40.py` — pure-Python and iverilog attempts to *run*
  the divider; both inconclusive for the reason M11 already gave (see below).

### Finding 1 — GB40 gate cone is a counter/accumulator, SPI-reachable
`m_countchk.py` on the 12 flops in the GB40 gate cone
(`R7C12/R13C8/R13C5/R12C12/R5C12_DFFE_*`):
- **3/12 self-feed and there are 11 among-group D edges** — not independent
  control latches. `R13C5_DFFE_0/4/5` form a self-feeding accumulator (each
  D-cone contains R13C5_0/4/5) = the divider/counter element; a pad `R19C7_IB`
  also feeds it.
- **`R12C12_DFFE_*` are fed by `R8C9`/`R8C10` — the SHARED 10-bit BSRAM_1/2
  address counter itself** (M9's `R8C9_*`/`R8C10_*`). So the write gate is a
  function of the address-counter phase.
- **`R13C8_DFFE_*` are fed by `R14C8`/`R16C9` — the SPI arm bank + SPI
  receiver** (`R14C8_Q2` is one of `ARM_FLOP_QS`; `R16C9` is the M11 SPI
  bit-counter). ⇒ **the BSRAM_1/2 write-clock gate is reachable from the
  arm/config write path.**

Stated carefully (avoiding M8's inverted-check trap): reachability alone is
necessary-not-sufficient, BUT here the cone is a *counter* (self-feeding
accumulator + address-counter phase) rather than a bare run/done gate like the
scope buffers' CEA (M8: `R13C2_LUT4_3` INIT 0x3300 = run & ~done). A counter
feeding a clock gate is the structural definition of a programmable divider.
**This is the strongest evidence yet that the slow timebase / auto-refresh rate
lives in the BSRAM_1/2 subsystem** — the buffer pair the osc firmware has never
read — and that its divisor is (re)loadable over SPI. It advances M9's
"decimated roll buffer" hypothesis from shape-argument to traced-mechanism.

### Finding 2 — the readout mux SELECT lines are real but route through the unpacker's F-lane gap
`m_readmux.py`: SO (`R19C5_IOBUF_B`) is reached from BOTH fast (1632 cells) and
slow (318 cells) paths, 316 shared — M9 confirmed. The earliest merge LUTs
(`R14C11/R14C13/R14C14/R15C13_LUT4_*`, INIT 0xff00 = pass-`I3`) take their data
on I2/I3 (FAST+SLOW) and their `I0`/`I1` SELECT inputs **dangle at
`R14C11_F5/F6/F7`** — adjacent LUT-slot outputs the unpacker never emitted. So
the channel/buffer read-select exists in the fabric but its select nets are in
the same dead-net class as the BSRAM pips.

### Finding 3 — why the divider won't SIM, precisely located (extends M11)
Both `m_divider.py` (Python) and `m_gate40.py` (iverilog, watching the gate
LUT outputs under the M7 forced-clock harness) show the GB40/GB10 gates flat.
Census of the SPI-receiver + arm cluster (`R16C8/R16C9/R15C9/R14C8/R14C9`, 98
cells) pins the exact dead nets: the flop **CLEARs are `*_LB21`** and clocks
`*_GB00`, i.e. the **long-wire (LW) branch network** — and that network is
undriven *at its source*: `R10C10_LWT*` ← `R10C10_UNK16x` (dangle) and the
`SS00` span wires are undriven. Root cause: **apicula's `_segment_data` has NO
`GW1N-2` entry and `db.segments` is empty**, so `create_segments()` emits no LW
spine/branch drivers. This is the SAME gap class as the BSRAM pips, but it
CANNOT be patched from `db.nodes` the way `bsram_alias_map.json` was — the
segment topology simply isn't in the chipdb.

### The concrete next step (apicula-side, PR-shaped)
Derive a `_segment_data['GW1N-2']` entry (chipdb.py ~L2985). GW1N-2 is a
1-row-band device like GW1N-1/GW1NZ-1 (`'rows': [(0, N)]`); those two share
`tap_start [1,0,3,2]`, `top/bottom_wires ('LT02','LT13')`,
`gate_wires ('A6','A7')/('B6','B7')`. A GW1N-2 entry modeled on them (with the
right `rows` extent = 0..18 and reserved_wires around the two center/BRAM
columns) would let `create_segments` populate `db.segments`, the himbaechel
arch-gen already consumes it (`gowin_arch_gen.py` L1667-1682), and gowin_unpack
would then emit the LW drivers — unblocking BOTH the SPI address decode (M9/M10
read-opcode sweep) AND the divider sim (M12). Validate by round-tripping an LW
design through the Gowin oracle (installed on mars) and diffing, the same way
the other devices' entries were derived. Until then the divisor's actual value
stays a bench question (osc read-opcode sweep on BSRAM_1/2).

Tools: `m_regime.py`, `m_readmux.py`, `m_countchk.py`, `m_divider.py`,
`m_gate40.py` (all under `tools/`, stdlib except the venv-only chipdb load).

## 2026-08-14 — M13: derived a GW1N-2 `_segment_data` entry — and it does NOT unblock the sim (M12's premise refuted)

Task: derive `_segment_data['GW1N-2']` (chipdb.py) so `create_segments()`
populates `db.segments`, per M12's "concrete next step", to unblock the SPI /
divider sim whose flops float on undriven long-wire (LW) nets (`R16C9_LB21`,
`R10C10_LWT*`, `*_SS00`).

The entry was derived and it populates `db.segments`. But a rebuild-and-re-unpack
test shows it does **NOT** drive a single one of the M12 LW nets, and the reason
refutes the M12 diagnosis. Logged honestly rather than as a win.

### What was derived (and how well-grounded each field is)

GW1N-1, GW1NZ-1 and GW1N-2 are **geometrically identical in every column
dimension**: `cols=20`, `center_col=9`, BRAM cols `[1-6, 13-18]` (verified by
loading all three chipdbs). GW1N-2 differs **only** in row count (19 vs 11).
Its vendor `.fse` even comes from `GW1N-1P5C` (same die, per
`chipdb_builder.py`). So the entry is the column-twins' entry with `rows`
restretched:

```python
'GW1N-2':  { 'tap_start':  [1, 0, 3, 2], 'rows': [(0, 18)],
             'top_wires': [('LT02','LT13')], 'bottom_wires': [('LT02','LT13')],
             'top_gate_wires':    [[('A6','A7')], [('B6','B7')]],
             'bottom_gate_wires': [[('A6','A7')], [('B6','B7')]],
             'reserved_wires': {(0,17,'A6'),(0,18,'A6'),(0,17,'A7'),(0,18,'A7'),
                                (0,17,'B6'),(0,18,'B6'),(0,17,'B7'),(0,18,'B7')}},
```

- **`rows` (0,18): VALIDATED** against the loaded GW1N-2 geometry (19 rows,
  `last_top_row=18`, single band). Rebuilt chipdb yields 40 segments,
  `bottom_row=18` for all, cols 0-19, idx 0-7 — structurally identical to the
  GW1N-1 reference except the taller band.
- **`reserved_wires` {cols 17,18}: VALIDATED as right-EDGE handling.** Running
  `create_segments` on GW1N-1 shows 17/18 are where the last full LW segment
  (start col 16, controls 15-18) runs out of room on a 20-col die; the reserve
  nulls the *top* gate wires there. It is NOT a center/BRAM reservation
  (`center_col=9` needs none on these parts). Identical col count ⇒ identical
  reserve.
- **`tap_start` [1,0,3,2]: ASSUMED, UNVALIDATED.** Copied from the exact
  column-twins on the argument that the LW main wire repeats every 4 cols and
  the col%4 phase layout is identical. Plausible, but this is the one
  fuse-derived field a relative does not *prove*. It was NOT validated against
  the Gowin oracle this session.

### Verified: `db.segments` populates (the narrow deliverable)

Rebuilt the real deployed artifact from vendor data:
`source tools/gowin-env.sh; python -m apycula.chipdb_builder GW1N-2`
(Gowin EDA is installed here at `/home/david/gowin/V1.9.11.03_Education`, so the
rebuild is real, not monkey-patched.) Result: `db.segments` 0 → **40**.
Check script + output: `tools/m_segcheck.py`.

### The skeptical finding: it changes NOTHING in the unpack/sim netlist

Re-ran `gowin_unpack` on `m5/scope.fs` with the patched chipdb and diffed
driver coverage against `m5/scope_unpacked.v`:

- **Total driven nets: old 41574 → new 41574 (delta +0).**
- `R16C9_LB21`: undriven before, **undriven after**. Every LW family (LB, LWT,
  LWB, SS, LWSPINE, LT02, LT13) has an identical driver count. **0 LW nets newly
  driven.**
- `db.nodes` is **byte-identical** old vs new (318 nodes, none touching LW). The
  segment entry adds to `db.segments` and to *nothing else*.

Root cause of the no-op: **`gowin_unpack` never reads `db.segments`.** It builds
inter-tile wire aliases from `db.nodes` only (`gowin_unpack.py:1341` "make wire
aliases from Himbaechel nodes", iterating `db.nodes.values()`). `create_segments`
writes only the `db.segments` dict; it adds no nodes/aliases/pips. Grep confirms
zero "segment" references in `gowin_unpack.py`.

Segments are consumed by the **forward / pack flow**: `gowin_pack.isolate_segments`
(sets `alonenode_6` isolation fuses from nextpnr's `SEG_WIRES_TO_ISOLATE`, which
nextpnr-himbaechel computes from `db.segments`), and the himbaechel arch-gen's
routing graph. None of that path feeds `gowin_unpack`'s output, which is what the
sim (`m_simarm`/`m_capture`) runs on.

### And LB21 is undriven on the WORKING siblings too

Decisive control: `R16C9_LB21` is **never a pip destination in any tile-type and
never a member of any node** — on GW1N-2 **and on the fully-supported GW1NZ-1 and
GW1N-1 alike** (it is only ever a pip *source*, feeding 350-480 pips per device).
So an undriven `LB21` at the unpack level is **normal apicula behaviour for these
long wires on every device**, not a GW1N-2 chipdb gap. M12's causal chain —
"empty `_segment_data` ⇒ `create_segments` emits no LW drivers ⇒ `LB21` floats ⇒
sim blocked" — is therefore **wrong on the unpack path**: `create_segments`
emits no drivers into the unpack netlist on any device, and `LB21` floats there
regardless. Same failure mode the project keeps logging: a fix proposed for a
mechanism that turned out not to hold.

### Bonus diagnostic (reverted): the thin-chipdb cause is `_clock_data`, not segments

Separately noticed GW1N-2's chipdb has only **318 nodes vs ~960** for the
siblings, because `fse_create_clocks` bails with "No clocks for GW1N-2 for now."
(`chipdb.py:2546`) — `_clock_data` has no GW1N-2 entry. Added a **provisional**
`_clock_data['GW1N-2'] = {'tap_start':[[1,0,3,2],[3,2,1,0]], 'quads':{(10,0,19,2,3)}}`
(spine_row = center_row+1 = 10, calibrated from the twins), rebuilt: nodes
318 → **1155**, clock creation runs. **Re-unpacked: still 0 new LW-branch drivers**
(`LB21` still floats). It also *reduced* GB-net assigns 128 → 24, a hint the
provisional `quads`/`tap_start` are not right. **Reverted** — out of scope and
unvalidated. Takeaway: even a working clock tree does not put `LB21` on a driver
at unpack; the LW-branch source is modeled through the segment MUX at PACK time,
not exposed as an unpack assign.

### Validated vs assumed — bottom line

| Claim | Status |
|---|---|
| `rows` = (0,18) for GW1N-2 | **VALIDATED** (geometry) |
| `reserved_wires` = {17,18} | **VALIDATED** (right-edge, 20-col twin) |
| `tap_start` = [1,0,3,2] | **ASSUMED** (column-twin; oracle not run) |
| entry populates `db.segments` | **VALIDATED** (0 → 40, rebuilt artifact) |
| entry unblocks the SPI / divider sim | **FALSE** (proven: +0 drivers, `db.nodes` unchanged, `LB21` floats on working siblings too) |

The entry is a **correct, necessary piece of GW1N-2 *authoring* support** (it
lets `gowin_pack` isolate LW segments instead of crashing, and gives
nextpnr-himbaechel the LW routing model). It is **not** the sim-unblock lever
M12 hoped for.

### What actually would unblock the sim (for a future session)

1. **A segment-AWARE sim harness.** Use `db.segments` *in the harness* to resolve
   each floating LW branch/tap wire (`LB*`, `LWT*`, `SS*`) back to its driving
   spine and force-drive it — the analogue of `bsram_alias_map.json` for BSRAM
   pips, but computed live from segment geometry. The chipdb entry is the input
   this needs; consuming it is the missing code.
2. **Restore LW connectivity into `db.nodes`** so `gowin_unpack` emits the
   aliases directly (bigger change to apicula's LW modeling).

### The oracle validation still owed (for `tap_start` / fuse positions)

Not run this session. Precise recipe (Gowin EDA is present here):
- Minimal design: one net driven onto a **long wire** (`GND`/`VCC`-fanout net,
  or a `BUFG`-free high-fanout signal) routed to sinks spanning a **known column
  range** on **row 0** (top gate row), forcing the tool to pick a specific
  segment gate.
- `gw_sh` synth+place+route → `.fs`; pack the same RTL with apicula.
- **Diff:** which segment gate wire (`A6/A7/B6/B7`) at which `col` Gowin's
  isolation/gate fuses select, vs `create_segments((0,col,idx))['top_gate_wire']`.
  Agreement across cols 0-19 validates `tap_start` [1,0,3,2]; a rotation
  (e.g. [2,1,0,3]) shows up as a constant col-phase offset.
- Repeat forcing the tap at cols 16-19 to confirm the {17,18} right-edge reserve.

Tools: `tools/m_segcheck.py` (both checks). Regenerate the re-unpacked netlist
with `python -m apycula.gowin_unpack -d GW1N-2 -o <out>.v m5/scope.fs` after a
chipdb rebuild.

## 2026-12-09 — M14: consolidation into ~/fpga + the dead-net census, and the SPI-counter sim blocker precisely located

Phase 0 of the re-homed program (see ../README.md): the whole project moved
from `~/gw1n2-apicula` into `~/fpga` (toolchain deps moved, symlinks left
behind; apicula vendored without `.git`, working-tree diff saved to
`tools/patches/`). Environment re-verified from scratch: fresh venv + patched
apicula re-unpacks the stock bitstream to a netlist identical to the previous
one (modulo cosmetic ordering), and the GW1N-2 chipdb rebuilds from the
GowinEDA oracle to the same netlist.

Phase 1 started with tooling, because M11's census was pin-level and guessy.
Three new tools (`tools/`):

- **`m_census.py`** — whole-netlist dead-net census (net granularity, alias-
  collapsed, module ports/constants excluded). **3157 dead nets / 12560 pin
  references** in `work/stock/scope_unpacked.v`, classified:

  | class | nets | pins | root cause |
  |---|---|---|---|
  | F (fast lane) | 1387 | 6367 | see below — two sub-classes |
  | other (phantom `_Q#` aliases + misc) | 1133 | 5203 | apicula alias table maps routing/channel nets to tile-internal wires of tiles with **no decoded bels at all** (e.g. R1C1 has zero instances yet `R1C1_Q4` feeds routing aliases) — same thin-node-table family as M13 (318 nodes vs ~960 siblings) |
  | GB (clock taps) | 183 | 327 | expected — TB force-drives them |
  | LB/LWT/SS/UNK (LW network) | 171 | 273 | undriven at source; M13 showed segment entries don't reach the unpack path. Chipdb clue found: `longfuses`/`longval` dicts (per tile-type) exist in the GW1N-2 msgpack — not yet explored |
  | CIN/X (ALU chains) | 139 | 242 | e.g. `R11C5_X04` feeds C0..C3 (ALU I2 lane); **no tile in the design drives any X04** — phantom-alias class, not a carry-chain-rule gap |
  | BSRAMSEL | 20 | 20 | floating `BLKSEL*` inputs on BSRAM instances — real gap, relevant to the M12 divider/read-mux questions |
  | CLKINFRA (SPINE/BDCLK/GT) | 119 | 119 | clock tree below the GB taps; PLL/spine undecoded (M11) |
  | RT (routing channel) | 5 | 9 | misdecoded inter-tile taps |

- **`m_cone.py`** — backward driver-cone analysis from named observables
  (presets: `spi`, `armflops`, `gate40`, `gate10`, `so`, `rearm`). This is
  the prioritisation tool: it says which dead nets actually matter for a
  given question. The SPI-counter cone is tiny: **28 cells, 10 dead nets**.

- **`m_simpolicy.py`** — dead-net *policy* + instrumented sim. Classifies the
  cone's dead nets and emits `work/stock/policy_<preset>.json`:
  clock infra → harness-forced; `LB*` feeding `*_LSR*` → **tie 0 (inactive,
  documented compromise until LW decode)**; everything else → **tie x** so
  gaps contaminate visibly instead of reading as accidental 0/z. Builds one
  vvp per GB-spine candidate and sweeps.

### The M11-refuted experiment, re-run with policy — half the mystery solved

`m_simpolicy.py sweep` (GB index driven from the SCLK pad, rest from clk,
5 real arm writes 0108/0203/0600/0700/08AD, R16C9 bit-counter watched):

- **The clock half WORKS**: at candidate GB00 the SCLK pad demonstrably
  reaches `dut.R16C9_CLK0` (edge-for-edge in the debug trace) — the M11
  conclusion "forcing the spine doesn't reach the counter" was an artifact of
  the floating CLEAR/D inputs, not of the clock forcing. GB00 = SCLK spine
  (M11's anchor-based mapping) is now sim-confirmed on the clock side.
- **The data half is blocked, precisely**: the counter's D-path input
  `R16C9_A0` aliases `R17C9_N25`, whose cone (5 cells) dead-ends at
  **`R17C14_F3`** (and `R17C14_F5` for the second path). Those are slot-3/5
  LUT output lanes in tile R17C14 that the unpacker never drove: the tile
  emits `LUT4_0/1/2` + six FFs + the unconditional MUX2 cascade tree
  (`make_muxes`, all `SEL*=VCC`), but **no LUT bel for slots 3/5** — and no
  `assign F3 = VSS` either (that tie exists only for `INIT==0xffff`, gowin_unpack
  L952-955). So the slots were configured in some mode the LUT4-only decoder
  doesn't recognise (LUT5/6 via the cascade tree is the obvious candidate;
  `removeLUTs`/ALU-replacement ruled out — no ALU instances in the tile), and
  the routing taps *from* those lanes (E80/W80/N80/S80/B0/X06/… fanout of F3)
  are emitted anyway, which is why the lanes look "used" everywhere.
- Verdict line: counter advanced only (2 vs baseline 1 transient toggles) at
  GB00 — consistent with "clock arrives, data is x". The x-policy did its job:
  it refused to let the sim pretend.

### What this sets up (next session, in order)

1. **Decoded-slot modes**: find what drives F-lanes of slots whose LUT bel
   didn't decode. Route in: GW1N LOGIC_CELL vendor docs / the `.fse` family
   files for GW1N-1P5C, and an oracle experiment (synth a LUT6-only design,
   diff which bel/attr bits appear vs a LUT4 design). Fix = teach gowin_unpack
   the slot modes (emit LUT5/LUT6 or the correct tie), which would likely
   dissolve a large share of the 1387 F nets *and* unblock the SPI-counter sim.
2. **LW decode** (LB21 class): explore chipdb `longfuses`/`longval`; the
   tap/isolation fuse positions must be derivable from the segment geometry +
   those tables. Until then the tie-0 policy stands and any conclusion that
   depends on async set/reset pulses is invalid.
3. **BSRAM BLKSEL pips** (20 nets): decide which BSRAM each BLKSEL* selects —
   directly relevant to M12's read-mux/divider questions.

Tools re-run cheaply: `python3 tools/m_census.py`, `python3 tools/m_cone.py
--preset spi`, `python3 tools/m_simpolicy.py {policy,build,sweep}`.

## 2026-12-09 (cont.) — M15: constant-1 LUT tie — 839 dead F-lanes resolved, and the SPI sim now runs (steered by nothing, as designed)

### The patch (vendored apicula, saved as tools/patches/0005-const1-lut-tie.patch)

The LUT fuse convention is "fuse set ⇒ INIT bit 0" (`val = 0xffff - sum`);
all-16-set ⇒ `val==0` ⇒ tied VSS (existing code). **Zero** fuses set ⇒
`INIT==0xffff` ⇒ constant 1 — but the `bels` key is only created when ≥1
fuse fires, so constant-1 slots were silently dropped while their F lane
stayed wired into routing. Fix in `tile2verilog()`: tie unclaimed
constant-1 lanes to VCC (exclusions: ALU-SUM and RAM16-DO claimed lanes).

Result on the stock bitstream: **dead nets 3157 → 2318, F-lanes 1387 → 548**
(+853 VCC ties; sorted-diff vs baseline = ties + cosmetic ordering only —
`work/stock/scope_unpacked_m15.v` is the new working netlist, baseline kept).

### Bit-level proof the tie is right (not a guess)

For R17C14 (the tile that blocked the SPI-counter sim in M14):
- LUT3/4/5/6/7 INIT fuses: **zero set** in the bitstream (probe: bel flag
  coords vs tile matrix).
- ttyp-17 logic tiles have **no other fuse store** (no longval table;
  shortval = {5, 25-28} only) — a wide-LUT config cannot be hiding.
- The routing taps **from F3/F5 are fuse-verified pips**: E800/W800/N800/
  S800 ← F3 (all bits set), X06/N100/S100/E100/W100 ← F3, N/S/E/W130 ← F3/F5.
  A working design cannot route a floating wire ⇒ F3 is driven ⇒ with zero
  INIT fuses, the only consistent value is constant 1.

### Harness race fix (the real reason "the counter never advanced" before)

M11-era sweeps force-drilled GB taps at t=0; the x→1 force transient itself
posed the edge, latching x into feedback FFs **before** constants settled —
Q stayed x forever regardless of the experiment. Fixed in `m_simpolicy.py`
two-phase bring-up: SPI pads idle at declared levels, all GB taps forced to
quiet 0 at t=0, #100 settle, then real sources applied.

### New sim truth (m15 netlist + policy, GB00=SCLK)

- The R17C14 state machine **runs**: Q0/Q1 cycle, data propagates
  R17C13_W83 → R17C9_N25 → R16C9_A0. The clock mapping (GB00=SCLK) and the
  constant-1 ties are both behaving.
- The R16C9 "bit counter" still sits at 0 — and that is now *explainable*:
  every state machine in the chain has its async CLEAR/LSR fed from **LB21**,
  which the policy ties inactive. Unsteered, they free-run; the counter's D
  logic never sees a frame-sync steer. The tie0 sanity check earned its keep:
  `R16C8_LB21` also feeds routing channel E22, so the tie fabricates a
  constant there too — documented, not silent.
- **M11's bit-counter premise is now suspect** (it assumed the counter counts
  16×/frame on SCLK; with steering tied off we can neither confirm nor
  refute). The LW decode is promoted to the top blocker: until LB21-class
  nets are driven from real segment fuses, the SPI receiver cannot be
  simulated *faithfully* — only *mechanically*.

### Remaining dead-net classes after M15 (from m_census on m15)

phantom-Q aliases 1133 (thin-node-table family, unchanged), F-lanes 548
(tie-excluded slots + sub-classes), LB/LWT/SS/UNK 171 (LW decode),
CIN/X 139, GB+CLKINFRA 302 (expected), BSRAMSEL 20, RT 5.

### Next (order changed)

1. **LW segment decode** (LB21 → LSR/E22 class): chipdb `longfuses`/`longval`
   are the entry point; the M13-derived `_segment_data['GW1N-2']` entry is a
   prerequisite for nextpnr-side LW modeling but does NOT feed gowin_unpack —
   the unpack-side fix must consume segment/fuse data directly.
2. Re-run the SPI sweep with LB21 driven: the counter-advances test becomes
   meaningful (and could confirm or bury M11's bit-counter reading).
3. The 548 residual F-lanes: classify tie-excluded slots (ALU/RAM16 claim)
   vs remaining sub-classes.

## 2026-12-09 (cont.) — M16: the long-wire network, decoded from apicula's OWN docs + bitstream cross-check

The M15 blocker (LB21-class nets undriven) turned out to have a documentation
trail we hadn't read: the vendored apicula ships **doc/longwires.md + fig/lw.png**
— the maintainers' reverse-engineered vendor architecture for the long-wire
(LW) system. Cross-checked every claim against the stock bitstream; the model
below is data-confirmed, and it resolves the M15 "contradiction".

### The architecture (doc + this bitstream)

1. **SS00/SS40 are quadrant BUSSES**, not single wires: SS00 aggregates
   LWSPINE0-3 (left) / LWSPINETR0-3 (right), SS40 the 4-7 siblings. Each bus
   is fed by a 4-way mux from the LW0..LW7 **source lines**, whose sources live
   in the two CENTER cells of the chip (doc type 81/82; adjacent 83/84) —
   on GW1N-2 that is ttyp 81 @(9,8), 82 @(9,9), 83 @(9,10), 84 @(9,11),
   80/85/86 flanking. Entry points to the LW system are CLK-pip positions
   (vendor `UfbIns` table: "[row, col, pip code]"; doc §E marks them with +).
2. **Bus ↔ vertical wire is HARD-WIRED by column** (doc §B table: col%4 →
   which spine of each bus feeds the column's vertical wire). GW1N-1's table
   (0→1, 1→0, 2→3, 3→2) is exactly the ASSUMED `tap_start [1,0,3,2]` — so
   M13's unvalidated assumption is now doc-consistent (per-device tables
   still owe an oracle check, but the phase is no longer a wild guess).
3. **Vertical wire ↔ horizontal branch**: single-bit fuse pips `LBO0←LT01`
   (48 tiles set) and `LBO1←LT04` (28 set) connect the vertical drop to the
   branch pair; the branch (LB{idx}1 across the tap coverage + LBO at the tap
   column) is one electrical net — exactly nextpnr arch_gen's segment nodes.
4. **Receivers** (doc §D matrix, matches the observed LB21 consumers in
   R16C9 exactly): CLK0/1/2, LSR0/1/2, CE0/1/2 muxes + N/S/E/W routing taps
   take LB wires as sources. LB wires are NEVER pip destinations — drivers
   only ever arrive via the branch net.
5. **End muxes** (`LT02←{A6,B6,F6,F7,SS00,SS40}`, one bit each, at the
   gate-row tiles) select LOGIC sources at a vertical wire's end. In the
   stock design they are set at top-row cols {0,4,5,8,9,12,13} (LT02←SS00)
   and row-9 cols {1,3,4,5,7,8,9,11,12,15} (LT00←SS00), plus LT10←B6 and
   LT30←B7 at (9,13..15). SS00-as-source pips are set but **SS00's own driver
   pips are set nowhere** — consistent with (1): the bus is fed by the center
   source muxes, not by per-tile pips.

### The LB21 resolution (and why M15 saw a contradiction)

`R16C9_LB21` (db 15,8) ∈ segment (0,7,2): tap column 7, coverage cols 6-9.
Its vertical wire LT01@(7,·) is fed **hard-wired** from SS00 bus spine 2
(7%4=3), and the router set `LBO0←LT01` at col 7 rows 10-15 — it used that
wire. M15's probe found no end-mux config at col 7 and concluded "undriven";
per the doc that probe was looking for the wrong thing: the bus side needs
no pip, only the logic side does. **The remaining unknown is one level up:
which LW source line the center muxes put on SS00 spine 2, and what feeds
that line.** The center cells are heavily configured (ttyp 81: 45 exact-set
pips incl. `S820←F4`; ttyp 86: `CLK0←GB50` etc.), so the data is there —
the decode is the next task, bounded and specified:

  a. map the bus-feed muxes (top/bottom gate rows) — which pip/bel selects
     LWn onto SS00/SS40;
  b. decode the center source cells' mux settings (ttyp 80-86) against the
     doc §E table (lines 40-47, UfbIns CLK entries, the "+" sources);
  c. then LB{idx} nets get drivers = center-source nets, and the SPI
     receiver's LSR steering becomes simulable for real (M15's tie-0
     compromise retires).

### Corrections to earlier notes

- M13's "tap_start ASSUMED" caveat: downgraded from unknown to
  doc-consistent (still owes the oracle round-trip for fuse POSITION, but
  the phase pattern matches the published table).
- The 17 "SS" dead nets in the census are bus-wire stubs whose drivers live
  in the center cells — not a separate gap class; they fold into (a)/(b).
- No new tool this session; the probes are reproducible from the log above
  (chipdb + bslib.read_bitstream + tile_bitmap; ~30-line scripts).

Next: build `m_lwmap.py` — union-find over {segment nodes, col%4 spine
links, LBO fuses, end muxes, bus-feed muxes, center source muxes} driven by
the bitstream, emitting per-LW-net driver assignments; then re-run the SPI
policy sweep with LB21 genuinely driven.

## 2026-12-09 (cont.) — M17: m_lwmap.py lands — LW netlist completion framework, first full-chip component census

`tools/m_lwmap.py`: union-find over global wire names implementing the M16
model verbatim — arch_gen segment nodes (hard), the col%4 bus↔vertical
hardwire (tagged `hw-bus`), and fuse-verified LW pips (soft, exact bitset
match, mirroring gowin_unpack). Per component it decides RESOLVED (one
distinct driven external source → emit `assign <undriven member> = <driver>;`
into a completion netlist), AMBIGUOUS (>1), or UNRESOLVED (with the touching
edges as the boundary). Clock-infrastructure sources (SPINE*/BDCLK/P*D/...)
count as driven — every harness force-drives them.

Run on the stock bitstream (m15 netlist):

| result | count | meaning |
|---|---|---|
| components | 349 | electrical LW nets across the chip |
| resolved | 22 | **all clock-side**: GT00←SPINE27 / GT?←P47D chains feeding GBO0/GBO1 — an independent re-confirmation of M11's anchor-based spine mapping (GB60/GB70 territory) |
| ambiguous | 0 | no conflicting multi-driver nets anywhere |
| unresolved | 327 | incl. the LB21 net (23 members: LB21 @ cols 6-9, LBO0/LT01 @ col 7 rows 10-15, end wires, SS00 stubs) |
| emitted aliases | 0 | nothing on the *data* side is completable yet |

Why zero data-side completions is the correct answer today: the driver of
every unresolved data-side LW net sits one level up, in the **center source
cells**. Probe of ttyp 81/82/83 @(9,8..10): their pip tables do offer
`LWSPINEBL0-7`/`LWSPINEBR0-7` dests (82 only) — **none set** in the stock
bitstream. So the LW0-7 source muxes of doc §E are not pip/bel-encoded;
they live in the vendor `.dat` layer (`UfbIns` entry points + logicinfo),
which apicula's partType-1 patch parses only partially. That is the precise,
bounded remaining task:

  a. parse/extend the `.dat` UfbIns + related tables for GW1N-1P5C;
  b. map center-cell mux settings -> LW0-7 -> SS00/SS40 spine selection;
  c. feed those edges into m_lwmap as an extra soft-edge class;
  d. re-run: LB-class nets gain real drivers, the tie-0 compromise retires,
     and the SPI receiver sim becomes faithful (M15's caveat lifts).

Tool notes (for reproducibility): family regexes must use two digits for
LB/GT (`LB\d\d`) — a one-character bug hid all LB members in the first run;
and `CLOCKISH` must use `.search`, not `.match` (pattern starts with `_`).
Outputs: `work/stock/scope_unpacked_m15_lw.v` (completion netlist; currently
identical to m15 since 0 aliases) + `work/stock/lwmap_report.json`.

## 2026-12-09 (cont.) — M18: the LW source layer IS the clock tree — convergence noted, decode scoped

Chasing M17's last mile (what drives SS00/SS40 for the data-side LW nets)
closed three dead ends and converged on one open problem:

1. **`UfbIns` dead end**: GW1N-1P5C's `.dat` UfbIns/UfbOuts are the
   *UserFlash* pin tables (cells (1,3)/(10,19)), NOT doc §E's long-wire
   entry points — the doc's table numbering belongs to another device's
   naming. Route abandoned.
2. **Center-cell pips dead end**: ttyp 81/82 offer `LWSPINEBL/BR0-7` pip
   dests; none set. The LW0-7 source muxes are not pip/bel-encoded here.
3. **Convergence**: the netlist shows the whole upstream chain dangling in
   one shape — no rPLL/PLLVR primitive emitted (M4's portmap gap), TRPLL*/
   BLBD* spine wires present but undriven, `LWT0-2 ← UNK16x` (unnamed
   clknames 153-169) dangling, and m_lwmap's only RESOLVED components being
   GT←SPINE/P*D chains whose "drivers" are TB-forced clock infra. I.e.
   **the LW network's sources are clock-tree outputs** (BUFS-style fanout,
   exactly what apicula's own doc says: "long wires are used for fast fanout
   signals"), and decoding them == decoding the clock tree.

This merges two previously-separate backlog items into one: M11's open
"GB60/GB70 via GT10 <- P47D undecoded" and Phase 1's "PLL portmap from the
partType-1 extended table @ 0x7b4a8". One decode job, listed in dependency
order:

  a. emit the rPLL primitive (or its CLKOUT nets) — needs the partType-1
     extended-table PLL portmap (M4 located the wire-index fingerprint);
  b. decode P*D / primary-clock selection feeding GT00/GT10 (and hence
     GBO0/GBO1 -> GB60/GB70 taps);
  c. decode BUFS-belt LWSPINE<-LWT edges the unpacker drops when the LWT
     source is an UNK clknet wire;
  d. feed a..c into m_lwmap as a soft-edge class "clock-source"; re-run ->
     LB-class nets get real drivers; retire the tie-0 compromise; the SPI
     receiver sim becomes faithful and the M11 bit-counter question is
     finally answerable.

No code changes this milestone beyond tooling already committed in M17;
this entry is the scope document for the next work session.

## 2026-12-09 (cont.) — M19: the stock bitstream now carries a real rPLL primitive; gw_sh runs on this box again

Three unlocks in one session, plus one honest boundary.

### 1. gw_sh environment fixed for THIS host (not old mars)
The mars-era recipe (LD_PRELOAD of system libfreetype) half-worked here: the
system also ships Qt 5.15.18 while gw_sh bundles 5.15.14, and any dlopen that
lands on /usr Qt trips "Cannot mix incompatible Qt library". Fix, verified by
a successful plain synth: preload freetype AND put `${GOWINHOME}/IDE/lib`
first on LD_LIBRARY_PATH. Codified in tools/gowin-env.sh. (Note: gw_sh STILL
cannot synthesize rPLL for GW1N-UV1P5*/GW1N-1P5C — the Education synthesis
library reports "There is no rPLL resource in current device" — so the
M4a oracle route is dead on this install; validation had to find another way.)

### 2. fix_plls relaxed (vendored patch, save as 0006)
GW1N-2's PLL attrs never decode an INSEL param, and fix_plls deleted every
rPLL lacking it — which is why no PLL ever appeared in the stock netlist.
Now: keep the primitive when the portmap carries wires (GW1N-2), still run
the param-driven fixes when present.

### 3. PLL portmap hypothesis (vendored chipdb patch, save as 0007)
- m4_pll_fp.py re-run: the partType-1 extended table at 0x7b4a8 begins with
  GW1NZ-1's PllIn[0:18] VERBATIM (18/36, rest -1) — same wire-index space,
  truncated/relocated. No PllOut fingerprint anywhere in the extended region.
- Since gw_sh can't synth rPLL here, the hypothesis was validated against an
  independent evidence chain instead: GW1NZ-1's built RPLLA portmap IS
  wirenames[PllIn/PllOut] (CLKOUT='F4'=idx36 etc.), so copying the sibling's
  arrays gives candidate names; M11's anchor-based spine mapping provides the
  falsification test.
- Result after rebuild + re-unpack of the STOCK bitstream (scope_unpacked_m19.v):
      rPLL PLL_0 (.CLKFB(R1C1_CLK2), .RESET(...), .RESET_P(...),
                  .CLKOUT(R1C1_F4), .LOCK(R1C1_F2), .CLKOUTP(R1C1_F7),
                  .CLKOUTD(R1C1_F6), .CLKOUTD3(R1C1_F5), .CLKIN(R1C1_CLK0));
  i.e. the single ttyp-50 tile @(0,0) now decodes as a fully-potted rPLL.
- Cross-check vs M11 (independent anchors): SPINE18/26 = TRPLL0CLK1 and
  SPINE21/29 = TRPLL0CLK2 appear exactly as M11 mapped GB20/GB50; the capture
  clock (IDDRC + BSRAM_0/3 CLKA) and the ADC-forward ODDR sit on those spines.
  Consistent. NOT yet proven: which F-wire is physically CLKOUT1 vs CLKOUT2
  (the _pll_loc ordering is copied from the sibling).

### Honest boundary
The PLL output local wires (R1C1_F4/F5/F6/F7) have no decoded connection to
the TRPLL0CLK* fanout wires — that last hop lives in the same undecoded-fuse
class as M18's clock-source items (and as the LW source layer). So: the
primitive, its config, and its input clock are now REAL in the netlist; the
output-to-spine fanout remains open. m_lwmap's clock-infrastructure treatment
can be upgraded to true PLL-driven sources once that hop decodes.

Cosmetic leftover: PLL attr codes 107/108 unnamed in pll_attrids (warnings
during unpack); two unknown-pin IO cfg codes remain WIP (pre-existing).

Next candidates (unchanged priority): the M18(a-d) clock-source decode —
which now additionally includes "PLL-out -> TRPLL fanout pip layer" — then
BSRAM BLKSEL pips, then the SPI-faithful sim.

## 2026-12-09 (cont.) — M20: PLL-out → TRPLL fanout decoded — it was an apicula device-gate gap, not a fuse class

The M19 "honest boundary" (PLL output wires with no hop to the TRPLL0CLK
fanout) turned out to be **architecture-level, not fuse-level**: apicula's
`fse_create_pll_clock_aliases()` extends each `TRPLL0CLKx` Himbaechel node
with the BUFS-row tiles that list it as a clock_pip source — but its device
gate listed nine sibling devices and NOT `'GW1N-2'`. GW1N-2's BUFS row
(ttyp 80-86 @ db row 9, cols 7-12) exposes `TRPLL0CLKx` sources exactly like
the siblings, so the nodes existed (M19 built them) but stayed local to the
PLL tile and never aliased.

### Fix (vendored patch 0008)
Added `'GW1N-2'` to both device gates in `fse_create_pll_clock_aliases`
(clock_pips branch + hclk_pips branch). Rebuilt chipdb; `TRPLL0CLK0..3`
nodes now span {(0,0) F4/F5/F6/F7 + pin nets} ∪ {(9,7)..(9,12) BUFS tiles}.

### Result (work/stock/scope_unpacked_m20.v; baseline/m15/m19 untouched)
The unpacker now emits, e.g.:

    `define R10C10_TRPLL0CLK1 R1C1_F5
    assign R10C10_SPINE18 = `R10C10_TRPLL0CLK1;

i.e. rPLL CLKOUTD3 pin (F5) → TRPLL0CLK1 → SPINE18/26; CLKOUTD (F6) →
TRPLL0CLK2 → SPINE21/29; CLKOUT (F4) → TRPLL0CLK0 → P46A. Full chain
primitive-to-consumer in one netlist.

### Verification (bit-level, independent of the alias code)
- Uniqueness: for SPINE18/21 @(9,9) and SPINE26/29 @(9,10), exactly ONE
  source bitset equals the union-region used bits — TRPLL0CLK1/2
  respectively, never a tie. Matches M11's behavioral anchors (GB20 capture
  clock, GB50 ADC-forward ODDR) with zero circularity.
- Methodology note (trap for future probes): per-source "all bits set"
  scoring is MISLEADING here — unused sources share bits with the winner.
  The authoritative rule is gowin_unpack's: used_bits = set bits inside the
  UNION of all source bitsets for a dest; match iff one src's bitset ==
  used_bits exactly. (My first scoring pass wrongly suggested "no match".)
- Row-0 census: GW1N-2 row 0 is all IO tiles (IOBA/IOBB/IOLOGIC/GSR + the
  ttyp-145 LW spine cell @(0,9)); unlike GW1NZ-1 there is NO CLKDIV-style
  special cell (NZ ttyp 71 @(0,5)) that could drive TRPLL0CLKx. So the rPLL
  remains the only plausible driver of those globals — the M19 assumption
  survives, now with the alias layer actually present.

### New, precisely-scoped open question: the PLL INPUT side
- The CLKIN/CLKFB/... input muxes (pips dest CLK0/CLK1/2 @(0,0), 28 sources
  each: GB00-70, LB01/11/21/41, E241/242, ...) have ZERO programmed bits
  (0 of 11 union-region bits set). No fabric clock input is selected.
- rPLL instance carries no decoded defparams beyond DEVICE; tile (0,0) has
  98 set bits, 79 explained by exact pip matches, 19 leftover concentrated
  in rows 2-3 cols 0-30 — the PLL attribute fuse region the incomplete
  ttyp-50 attr tables cannot name (same root cause as missing INSEL and
  codes 107/108).
- Hypotheses for the input, in order: (1) CLKIN pin is hardwired on silicon
  (dedicated path, no fuse) — e.g. from the crystal/OSC pin adjacent in row 0;
  (2) the sibling-copied PllClkin table points CLKIN at the wrong local wire
  on this die (the extended table's PllIn[0:18] match suggests index-space
  reuse, but CLKIN's entry may differ); (3) stock design genuinely leaves the
  rPLL input unconnected and TRPLL0CLKx float (contradicted by the scope
  working on hardware + M11's live capture clock).
- Also spotted: pip LT02←SS00 IS set inside the PLL tile — an LW-family pip
  in an unexpected place; file under decode item (d) when sweeping LW pips.
- Cosmetic: N820←F7 passes per-source all-set but fails union-equality
  (other bits in N820's region set) — unpacker correctly does not emit it.

### Repro
  source tools/gowin-env.sh
  cd tools/apicula && .venv/bin/python -m apycula.chipdb_builder GW1N-2
  .venv/bin/python -m apycula.gowin_unpack -d GW1N-2 \
      ../../work/stock/scope.fs -o ../../work/stock/scope_unpacked_m20.v

Next: the PLL-input question above (oracle-free: residual-bit census vs
attr-table completion, plus a PllClkin alternative-wire sweep), then decode
items (b) P*D→GT00/GT10 and (d) bus-feed/center-source muxes, then BSRAM
BLKSEL pips. m_lwmap unaffected today (defines not consumed by its graph;
LW data-side components unchanged).

## 2026-12-09 (cont.) — M21: the GB/GT clock-tap layer lights up; the GT<-SPINE phase rule falls out (106/106)

Two vendored changes and one derivation; decode item (b) is empirically solved.

### 1. `_clock_data['GW1N-2']` added (patch 0009, marked HYPOTHESIS)
`fse_create_clocks` early-returns for devices absent from `_clock_data`, which
is why no GB/GT tap aliases ever appeared. Entry copied from the siblings with
measured adaptations: tap_start [[1,0,3,2],[3,2,1,0]] (geometry identical per
M4; independently corroborated by M4's segment-table [1,0,3,2]), quads
{(10, 0, 19, 2, 3)} — GT-mux row measured at db row 10 (ttyp 18/19/126), band
= full height, qno 2/3 fixed by the observed GT00 mux source lists (left tiles
list SPINE16-19, right SPINE24-27). center_col=9 from the die's own grid.
The die's own `cmux_ins` table is fully populated for GW1N-1P5C (all eight
PCLK pin positions; the sibling has four as -1) — vendor data agrees clocks
exist at those pads.

Result (scope_unpacked_m21.v): +370 defines, 0 lost, assign set semantically
identical to m20 (verified by backtick-normalized sorted diff; raw diff is
dominated by emission-order churn across rebuilds — compare normalized, not
byte-wise). New layers:
- GB taps: e.g. `define R3C20_GB20 R3C16_GBO0` (83 GB20 refs);
- BDCLK globals bridged to boundary-tile CLK wires: TRBDCLK0/1 == db(0,10)
  CLK0/1 — the same tile the die's cmux_ins puts PCLKT0/T1 on; TLBDCLK2 ==
  db(9,0) CLK0; BLBDCLK3 == db(18,9) CLK1 (the tile M11 traced to the SCLK
  pad); BRBDCLK1 == db(11,19) CLK2. Those CLK wires are fed by ordinary
  decoded fabric routing (mux selects X04/W242/S242/E242 segments), so M10's
  fabric attributions (LUT4 cluster, DFFE, SCLK pad) survive contact with the
  new aliases — the BUFS-row mux selects now terminate in real drivers.
- The 106 `GBO0<-GT00`/`GBO1<-GT10` fuse pips were already emitted (they are
  ordinary single-source pips) — the middle hop of the clock tree was always
  there; only its two ends were missing.

### 2. Degenerate GT mux tables are ARCHITECTURAL, not a bug
GW1NZ-1's GT00/GT10 clock_pips have exactly one distinct bitset per mux (all
sources share it), same as GW1N-2. The fuse region carries tap ENABLE only;
source identity is positional. Consequence: the `assign R11Cx_GT00 =
R11Cx_SPINE19/27` lines in m15..m20 are last-wins artifacts of gowin_unpack
on these tables — M11/M17's per-column GT readings must be reinterpreted
through the phase rule below. (Their behavioral conclusions rest on other
anchors and stand.)

### 3. The phase rule — derived, then validated 106/106
For every fuse-set GBO<-GT edge (r, c): the arch node says which GB channel
that GBO0/GBO1 instance ties (GB{p}0 / GB{p+4}0); the rule predicts p from
the column phase:

    left  (c <= 9):        p = [1,0,3,2][c % 4]
    right (c >= 10):       p = [3,2,1,0][(c - 10) % 4]   (== left table, phase shifted +2)

    GT00@(r,c) ~ SPINE{quad*8 + p},  GT10@(r,c) ~ SPINE{quad*8 + p + 4}
    (quad = 2 left, 3 right)

Fit: **106 agree, 0 disagree, 0 skipped** — every enabled tap in the chip sits
exactly on a predicted tap column with the predicted channel phase. Cross-
checks that make this more than self-consistency: the model simultaneously
reproduces every fuse-selected BUFS mux (SPINE18<-TRPLL0CLK1, SPINE16<-
BLBDCLK3, SPINE29<-TRPLL0CLK2, ...) AND M11's month-old behavioral anchors
(GB00=SCLK into the SPI receiver flops, GB20=capture into IDDRC/BSRAM_0/3
CLKA, GB50=ADC-forward ODDR). Three independent lines agreeing.

Byproduct: GB70-left/right should be SPINE23/SPINE31 under the rule (M11 had
left GB60/GB70 "undecoded via P37D/P47D" — that reading was the last-wins
artifact). Verify when implementing.

### Still open (next focused pass)
1. IMPLEMENT the rule in the vendored chipdb (GW1N-2-gated, hypothesis-tagged
   nodes tying GT00/GT10@(r,c) to the phase-selected SPINE) so the unpacker
   emits the join; target: trace R1C1_F5 -> ... -> GB20 -> IDDRC/BSRAM CLKA
   with zero TB forces. Expect M22.
2. Question the GT10-vs-P*D alternative: GT10 muxes also list P36/P37 dcs
   inputs; stock enables GT10 taps in 11 columns — confirm none of the design's
   GT10 usage actually rides a P*D wire (P37B<-TLBDCLK2 is fused at the BUFS
   row; whether any GT10 tap selects it positionally is undecided by enables
   alone).
3. PLL input side remains as scoped in M20 (CLKIN mux blank; trim registers
   PLLREG0/107/108=3 are the only programmed attrs).

Repro: builder + unpack commands as M19/M20; fit script logic is in this
entry (nodes X*tY*/GBO* members + td.pips GBO<-GT exact-bitset test + phase
rule). Hash-order caveat: normalize diffs across rebuilds.

## 2026-12-09 (cont.) — M22: the phase rule is LIVE — full clock chains verified from rPLL pins and the SCLK pad to their GB nets, zero testbench knowledge

Implements M21's derivation as fuse-conditional aliases in the vendored
unpacker (patches 0010 gowin_unpack / 0011 codegen). Target met: trace
`R1C1_F5 -> ... -> GB20` completes **inside the netlist**, no TB forces.

### What emits what
- `emit_gt_tap_aliases()` (GW1N-2-gated post-pass): for every ENABLED GT00/GT10
  tap region (exact union-bitset test), alias the column's declared GT wire to
  the phase-selected SPINE root. 16 joins emitted; 6 dropped with warnings —
  they target SPINE22/23/30/31, which have **no BUFS-row mux and no declared
  wire anywhere** on this die (six spines — 6,7,22,23,30,31 — are unmuxed;
  likely absent silicon or permanently unwired). Honest no-join state, logged.
- Anchoring subtlety (cost one debug cycle): the node pass may root a vertical
  GT group at an UNDECLARED instance (row 0 tile without a local pip reference);
  defines for undeclared names are never emitted, so joining there silently
  drops the link. Fix: anchor on the first DECLARED wire of the column
  (scanning all rows) and repoint sibling members at it.
- `parse_tile_` ambiguity suppression: when several sources share the exact
  used bitset, NONE is emitted anymore (the old loop kept the LAST match —
  arbitrary). Suppressed count on the stock bitstream: **22, every one a
  row-10 GT mux**; nothing else in 115 KB of fuses was ambiguous. This removes
  the `assign R11Cx_GT00 = R11Cx_SPINE19/27` last-wins artifacts present since
  m15 (M11/M17's per-column GT readings: superseded by the phase rule; their
  behavioral conclusions rested on other anchors and stand).

### Determinism (needed for honest diffs)
Four hash-order churn sources fixed (node-root tie-break `(len, el)`, sorted
port/wire/iob iterations in codegen+unpack): two consecutive unpacks are now
BYTE-IDENTICAL (`cmp`). All previous artifacts (m15..m21) predate this and are
order-nondeterministic; compare them normalized, not byte-wise.

### Codegen alias hygiene
Aliased wires lose their `wire` declaration and live only as `define` macros;
references must carry the backtick or the simulator silently creates implicit
nets. Primitive ports were emitted bare (potential silent disconnects for any
aliased sink — e.g. the 1584 BSRAM pin-net class once backticked blindly).
Fix: `defined_aliases` = aliased AND declared; only those get backticks in
assigns and primitive ports. Post-fix compile of m22 with the bundled
oss-cad-suite iverilog: **0 undefined-macro warnings** (m20 baseline had a
different benign set; the BSRAM pin nets stay bare = pre-M22 behavior).

### Verification (netlist-graph traces, union-find over defines+assigns)
| source | component | reaches |
|---|---|---|
| R1C1_F5 (rPLL CLKOUTD3 = TRPLL0CLK1) | 128 wires / GB20 only | SPINE18+26, all GB20 taps |
| R1C1_F6 (CLKOUTD = TRPLL0CLK2) | 14 wires / GB50 | SPINE21+29 |
| R19C5_F6 (SCLK pad IBUF out) | 123 wires / GB00 | incl. **R16C9_GB00 — the SPI-receiver flop clock wire** (M11 anchor A), roots at R19C5_CLK1 |

GB20/GB00/GB50 membership means every arch-tap + fuse-pip hop between the
spine and those channel wires is now one electrical net in the artifact.
Consumers reach GB wires via in-tile CLK assigns (not direct primitive ports).

### Still open (unchanged priority)
1. Sim harness upgrade: rPLL needs a behavioral model (or keep forcing the
   TRPLL-side wires — now provably equivalent for GB20/GB50); CLKIN input-side
   attribution still open (M20 scope).
2. GT10-vs-P*D alternative: enables alone cannot exclude a P*D source riding
   some GT10 taps (P37B<-TLBDCLK2 is fused at the BUFS row). Positional rule
   assumes spine taps; flag for the BSRAM CLKB (GB70?) investigation.
3. m_lwmap does not yet follow `define aliases — upgrading its graph would let
   the LB-class completion ride these chains; queued.
4. BSRAM BLKSEL pips (the original Phase 1 tail).

Repro:
  cd tools/apicula && .venv/bin/python -m apycula.gowin_unpack -d GW1N-2 \
      ../../work/stock/scope.fs -o ../../work/stock/scope_unpacked_m22.v
  (expects: "GT<-SPINE tap aliases emitted: 16", "suppressed 22 ambiguous")

## 2026-12-09 (cont.) — M23: chain-driven simulation — SCLK reaches the SPI-receiver flops with ZERO GB forcing

The M10/M11 harness force-drove every GB tap per experiment (the sweep that
*found* GB00=SCLK). Since M20-M22 the clock topology is decoded inside the
netlist, so the forcing can finally come off. New tooling:

### tools/m_expand.py — macro netlists -> flat netlists
The M20-M22 artifacts express merges as `define macros; iverilog understands
them, but the Python cone/policy tooling (m_cone regexes) cannot. The
expander resolves every macro reference to its root, drops the define lines,
and self-checks (all 38,057 macro merge edges survive verbatim as flat
assigns, 0 residual tokens). It also **declares 621 dangling references**:
a latent gap since M21 — Himbaechel node roots may be UNDECLARED instances
(e.g. row-0 GT10 whose tile never references it locally), leaving assigns
like `GB70 <- R1C15_GT10` with dangling identifiers that only implicit-net
leniency kept alive (iverilog rejects them at elaboration: 'Unable to
elaborate r-value'). Explicit `wire` declarations preserve intended semantics;
macro artifacts are untouched (historical), the fix lives at the flat layer.
Post-fix elaboration with the harness models: **0 errors**.

### tools/m_simchain.py — the no-forcing harness
TB: SPI pads idle at protocol levels AT DECLARATION (M15 race fix kept);
clk is gated quiet for 100ns then free-runs (M15 two-phase discipline for
the one free-running source); policy tie0/tiex applied (regenerated on the
flat netlist: cone=29 cells, **3 dead nets — all LB tie-0, clock_infra=0**,
the chains drive them; unclassified=1 is the known LB21->LSR0/1/2 pattern).
The ONLY forces left on the clock side: `R1C1_F4/F5/F6 <- clk` — the sim
rPLL model is a parameter blackbox and the PLL's CLKIN attribution is still
open (M20), so the three output pins get the TB clock (topologically
equivalent to a perfectly-locked PLL).
Probes: IBUF output (R19C5_F6), BUFS-row SPINE16, and the receiver flops'
own CLK nets (R16C9_CLK0/1/2).

### Result (work/stock/simpolicy_m22_flat/, reproducible)
    [W2-postspi] ibuf_out=160 spine16=160 r16c9_clk0=160 r16c9_clk1=160 r16c9_clk2=160
    VERDICT: CHAIN INTEGRITY OK
160 = 5 frames x 8 bits x 2 bytes x 2 SCLK edges — **exact stimulus
arithmetic at every probe**, idle windows show only the single 100ns-settle
transient (count=1, uniform). SCLK now propagates
pad -> IBUF -> routed fabric -> BLBDCLK3 boundary bridge -> SPINE16/24 ->
GT00 taps -> GBO0 -> GB00 -> R16C9 CLK pins as one electrical net, with no
testbench knowledge of where the clocks go. Second run reproduces identical
counts.

### Honest limitations (what this does NOT yet prove)
1. The bit-counter is still silent (spiCnt=0) — EXPECTED: its steering nets
   are the LB21 tie-0 compromise (M15). Counter advance stays gated on the
   LW data-side decode (M18 a-d); acceptance for M23 was re-scoped to chain
   integrity accordingly.
2. GB20/GB50 domains ride a FORCED PLL (blackbox + unresolved CLKIN), not a
   decoded input side.
3. GB60/GB70 remain dead in the artifact (ghost spines 22/23/30/31 + the
   GT10-vs-P*D ambiguity suppression) — so the fabric clock-gate cluster
   (TRBDCLK0/1, which M10 traced to GB70-dependent logic) and the BSRAM_1/2
   write-clock domain are NOT live in this sim. They are the next decode
   targets, not sim bugs.

Repro:
  cd tools && apicula/.venv/bin/python3 m_expand.py ../work/stock/scope_unpacked_m22.v
  apicula/.venv/bin/python3 m_simchain.py build && apicula/.venv/bin/python3 m_simchain.py run

## 2026-12-09 (cont.) — M24: ghost spines are architectural; the oracle campaign is PROVEN viable; phase rule gains vendor confirmation

The GT10-vs-P*D question (M23 limitation #3) attacked from four angles in one
session. Findings, then the go-decision for the decode campaign.

### 1. Ghost spines exist on BOTH dies — architecture, not die defect
Mux-dest census over every clock_pips table: GW1NZ-1 and GW1N-2 are missing
the SAME spine indices {6,7,14,15,22,23,30,31}. This chip generation simply
has no such wires. Consequence: GT10 taps whose phase maps to p2/p3
(SPINE22/23 left, SPINE30/31 right) CANNOT be positional spine taps — the
GT10 mux's P36/P37/P46/P47 (dcs) sources are the designed alternatives,
which is why they sit in the source list at all.

### 2. The dead set is exactly the ghost-phase columns
Post-M23 flat-netlist census: 2008 dead nets (from 2318 at M15), of which
CLKINFRA = **6** — and those 6 are precisely R1C{3,7,11,12,15,19}_GT10 =
db cols {2,6} (left, ->SPINE23) and {10,11,14,18} (right, ->SPINE30/31).
Five feed GB70 chains; col 11 feeds GB60 through exactly ONE assign — an
independent match with M11's "GB60: 1 tap" observation. GB60/70 consumers
(47 wire instances; BSRAM_0/3 CLKB + fabric gate cluster per M11) are the
domains this leaves dark in sim.

### 3. Carrier candidates, with fuse evidence
BUFS-row dcs selections present in the artifact: P37B<-TLBDCLK2, 
P47B<-TLBDCLK2, P46A<-TRPLL0CLK0 (=rPLL F4/CLKOUT). Cone-purity probe: pad
R5C1_IA's IBUF output forward-cone is NINE wires and contains nothing but
P37B/P47B — a dedicated clock-input pad whose only role is feeding the dcs
carriers. board_revisions.md says "FPGA clock: 25.000 MHz oscillator", so
the leading hypothesis is TLBDCLK2=25MHz osc -> GB60/GB70 system domains,
with rPLL-F4 via P46A as the right-half alternative. Per-column assignment
is NOT statically decidable (degenerate enables) — needs the oracle route.

### 4. Oracle feasibility: PROVEN (tools/m24_clockroute_probe.py)
gw_sh DOES route clocked designs for this part (the M19-era rPLL refusal was
library-specific, not general):
- Variant A (pin clk -> counter): full reference chain written by the vendor
  router: `SPINE16 <- PCLKL0` (mux fuse!) -> GT00 join -> GBO0<-GT00 pip ->
  GB00 arch taps -> `assign R9C7_CLK0 = R9C7_GB00` -> flops. Every structure
  class matches stock. PHASE RULE CHECK: the vendor's chosen spine (S16 at
  col 5) equals the rule's prediction (5%4=1 -> p0 -> S16). 
- Variant B (fabric-gated clock, q&en LUT — stock's TRBDCLK mechanism class):
  router injected the gate output via boundary-tile local CLK2 net:
  `BLBDCLK1 == db(11,0) CLK2`, `SPINE18 <- BLBDCLK1`, GB20 taps. This is
  EXACTLY the M21 bridge mechanism stock uses (TRBDCLK* == boundary CLKx) —
  fabric-to-clock-tree injection now has vendor ground truth. Phase-rule
  check: vendor joins col1->SPINE16 and col7->SPINE18; rule predicts p0/S16
  and p2/S18. **Vendor-confirmed spine joins: 3/3.** (Two apparent MISSes
  were same-column vertical-grouping aliases, not spine joins.)
- Artifacts: work/oracle/probe_{A,B}.fs + _unpacked.v (distinct bitstreams).
- Side finding: every GW1N-2 unpack since M19 emits a PHANTOM unconnected
  rPLL (the bel always instantiates; ports default-tie). Harmless — sim
  forces override — but explains `rPLL PLL_0` in probe netlists that never
  asked for one. Consider gating emission on decoded attr presence later.

### Decision
The diff-fuzz campaign for the ghost-column carriers is viable and cheap-ish
(one gw_sh run per variant, ~2 min each): vary clock pin among the eight
cmux_ins positions and/or LOC-constrain sinks toward ghost columns, read
back which dcs/spine fuses the router programs, and cross-check against
stock's enabled-tap column set {2,6,10,11,14,18}. Until it lands, sim scope
stays as documented in M23 (SPI receiver unaffected; GB60/70 domains dark).
LB data-side decode (M18 a-d) remains the critical path for counter advance
and is NOT blocked by any of this.

Repro: cd tools && source gowin-env.sh && apicula/.venv/bin/python3
m24_clockroute_probe.py A|B

## 2026-12-09 (cont.) — M25: ghost-column GT10 taps joined via dcs fallback (HYPOTHESIS H1) — GB70 domain alive in sim at exactly 25 MHz

Closes the M24 open question as far as static analysis can, with the residual
ambiguity explicitly flagged.

### The reasoning chain (all pieces independently sourced)
1. doc/architecture.md (vendored): "4 primary and 4 secondary spines in each
   direction... every tile along the spine has two fuses enabling a
   primary/secondary tap running the full height... each tile hardwired to
   one primary and/or one secondary tap... one fuse connects the vertical tap
   to a horizontal branch; GB0-3 = primary branches, GB4-7 = secondary."
   -> GT00/GT10 ARE the primary/secondary taps; positional hardwire = our
   phase rule; the per-tile fuse = the GBO<-GT pips. All confirmed.
2. wirenames.py comments: P{quadrant}{6,7}{A-D} naming, quadrant map
   2/1 top, 3/4 bottom; GT00 mux source lists contain SPINES ONLY while
   GT10 lists add the P?6/P?7 dcs families -> dcs are the secondary-tap
   alternatives, exactly where M24 showed secondary spines are ghosts.
3. Ghost phases: left cols {2,6} = p3, right {10,14,18} = p3, {11} = p2.
   Stock's ONLY fused dcs sources: P37B<-TLBDCLK2 (left family!), P47B<-
   TLBDCLK2 (right p3 family), P46A<-TRPLL0CLK0=rPLL F4 (right p2 family).
   Every needed family has exactly one driven member; every other P*D wire
   is blank. The fit is perfect -- but the p2/p3 <-> ?6/?7 assignment is an
   order-preserving INFERENCE: H2 (swapped) fits the same fuses. Unresolvable
   statically; documented, tagged, flippable (_M25_DCS_FALLBACK).
4. Pad semantics corroborate: R5C1_IA IBUF-out cone = 9 wires = P37B/P47B
   only (dedicated clock-in pad; board_revisions.md: 25 MHz FPGA oscillator).

### Implementation (vendored gowin_unpack, patch 0012)
emit_dcs_fallback_aliases(): for every ENABLED GT10 whose phase-spine index
has n%8 in {6,7} (the architectural ghost set, both dies), group the column's
declared GT10 wires, anchor on the first, alias to the RESOLVED ROOT of the
driven member of the preferred dcs family (letter detected from THIS
netlist's assigns -- never hardcoded, so probe netlists without dcs drivers
get no joins). Prints one HYPOTHESIS line per join.

### Verification
- Macro netlist: 6 joins emitted; BYTE-IDENTICAL across runs; M22's 16 real
  spine joins untouched (regression check).
- Graph traces: R5C1_F6 (osc IBUF out) component = 366 wires incl. GB70;
  R1C1_F4 (rPLL CLKOUT) component now includes GB60 (col-11 join); F5->GB20
  unchanged.
- Flat re-expand: 0 compile errors (dangling refs 621->615).
- SIM (m_simchain extended: TB toggles R5C1_IA at 25 MHz -- forever #20):
  probes ibuf25/gb70 count IDENTICALLY in every window and match the exact
  period arithmetic (W0:100, W1:1500, W2:3500, W3:2500 = window/20ns);
  SCLK-integrity probes unchanged at 160x5. CHAIN INTEGRITY OK.
- Census on the new flat: **CLKINFRA dead class extinct** (was 6 nets/47
  pins); total dead 2008->2002. Remaining classes are data-side (LB 140,
  LWT 11, SS 17, UNK 3), ALU internals (CIN 88, X 51), BSRAMSEL 20, plus
  mostly-unused *Q flop outputs.

### What this means physically (pending H1/H2 resolution)
Under H1: GB70 = the 25 MHz oscillator domain -> BSRAM_0/3 CLKB (read path)
and the fabric gate-cluster inputs run at SYSTEM rate while capture writes
run at PLL rate (GB20) -- a very sane scope architecture. GB60 = rPLL CLKOUT
(single consumer). Under H2 those swap. Either way both domains are now LIVE
in sim; the gate-cluster LUTs (TRBDCLK0/1 sources) finally have their GB70
feed. Next verification opportunity when wanted: probe a TRBDCLK0/1 consumer
and confirm gating behavior at 25 MHz.

### Resolution paths for H1 vs H2 (queued, cheap-ish)
- Oracle: gw_sh + INS_LOC-constrained sinks near a right-half p2-phase ghost
  column (e.g. col 11) with a fabric-generated clock; read back which dcs
  family the router programs (probe methodology proven in M24).
- Bench: the MCU controls acquisition; a gated-clock scope trigger experiment
  could fingerprint the 25M-vs-PLL rate on a readable path.

Repro:
  cd tools && apicula/.venv/bin/python -m apycula.gowin_unpack ... (as M22)
  apicula/.venv/bin/python3 m_expand.py ../work/stock/scope_unpacked_m22.v
  apicula/.venv/bin/python3 m_simchain.py build && ... run

## 2026-12-09 (cont.) — M26: H1/H2 oracle campaign — inconclusive by reproduction, but H1 strongly supported; INS_LOC cracking unlocks forced-placement probes

Goal: discriminate M25's residual ambiguity (p2/p3 <-> P?6/P?7 bank assignment)
with vendor ground truth. Outcome: the discriminator CANNOT be reproduced on
this Education install, but the campaign produced four durable findings and a
new evidence strand favoring H1.

### 1. INS_LOC cracked (tools/m26_loc_syntax.py)
- Working syntax: `INS_LOC "inst" R{row}C{col};` (tile-name form). Comma form
  `INS_LOC "x" 11,10;` PARSES without error but does NOT place (silent drop —
  method trap: rc=0 proves nothing); `(r,c)` form is a parse error; `top/inst`
  form ignored. Tile-name form verified by connectivity back-trace (user flop
  found exactly at the named tile).
- Structural primitives pass synthesis untouched (DFF, LUT4 with defparam
  INIT=16'h8888 for I0&I1 — Gowin INIT convention: I0 = LSB).

### 2. rPLL is blocked even structurally (variant H)
EX0312 "no rPLL resource" fires at ELABORATION of the primitive instance —
the Education library simply lacks the resource for this device. The most
faithful stock-topology reproduction (rPLL output -> dcs, as stock's
P46A<-TRPLL0CLK0) is therefore impossible here.

### 3. Package-table subset: stock's oscillator site is unreachable (variants C/E/J/K)
- Pin<->tile mapping confirmed against chipdb (tbrl2rc/rc2tbrl_0): L/R{n} <->
  row n (named R{n}C1/C20); T/B{n} <-> col n. Cross-checks: pin 9 (IOL12A) ->
  named R12C1; pin 14 (IOB2A) -> named R19C2; IOR13 pins -> R13C20.
- Stock uses pads at named R5C1 AND R15C1 (oscillator IBUF + ADC-clock ODDR on
  R5C1!) — but IO L5/L15 are NOT in the Education QFN48XF table ("Can't find
  pad location 'IOL5A' in current package", CT1113). The OEM tool had a fuller
  package DB (or a different part variant). => the site-hardwired dcs-only
  oscillator pad cannot be reproduced.
- Forcing experiments with what IS bonded: variant E (two pin clocks, sinks
  INS_LOC'd into db col 11) — router honored 3/4 placements, fed everything
  from NEIGHBORING columns' primary taps via spanning GB branches; clkB's cone
  went dangling (anomalous, superseded by J/K). Variants J/K (fabric-gated
  clock, all four sinks hard-placed INSIDE ghost columns db col 2 / col 11):
  router injected the gate via the boundary BDCLK mechanism (BLBDCLK1 <-
  R12C1_CLK2, same as M24 variant B), tapped REAL primary spines (col 2 case:
  SPINE16/18 at db cols 1/3; col 11 case: SPINE26 at db col 11 — the phase
  rule's exact prediction, another vendor confirmation), and NEVER enabled a
  ghost GT10 or touched a dcs wire (0 dcs assigns in all variants).
  CONCLUSION: the vendor router always routes around ghost secondaries while
  real spines exist; the dcs path opens ONLY for site-hardwired sources.

### 4. Stock SCLK cone: every stock clock but the oscillator rode BDCLK/spine
Flat-netlist forward cone of the SCLK IBUF out (R19C5_F6, 77 wires) reaches
the tree via R12C10_CLK2 (BDCLK injection at db(11,9)) -> SPINE16/SPINE24.
So the stock router had spine/BDCLK available to pad clocks generally, yet
connected the R5C1 pad ONLY to P37B/P47B — best explanation: that site's IBUF
output is hardwired to the dcs muxes (dedicated clock-in site), consistent
with M24's 9-wire cone. M25's "dedicated clock input pad" characterization is
now better supported.

### H1/H2 status after M26
- Oracle reproduction: BLOCKED (no L5 site; no rPLL). Logged as a dead end for
  this install; a full-licensed toolchain or bench experiment remain open paths.
- NEW evidence strand (router economics): stock drove TLBDCLK2 into BOTH P37B
  and P47B. Under H1 both feed enabled p3-ghost taps (5 columns, both halves).
  Under H2 the P37B drive feeds NOTHING (left p3 taps would read the undriven
  P36 bank) and the enabled left taps {2,6} become dead-ends — a vendor router
  does not typically create dead-end drives/enables. H1 strongly supported,
  NOT proven; M25 joins stay HYPOTHESIS-tagged (support upgraded in code
  comment). Bench discriminator still open: PLL-rate vs osc-rate fingerprint
  on a readable path (GB60 vs GB70 consumer behavior).

### Artifacts
work/oracle/probe_{C,E,J,K}.fs + _unpacked.v; tools/m26_loc_syntax.py,
m26_force_variant.py, m26_rpll_probe.py, m26_gate_probe.py.

Repro: cd tools && source gowin-env.sh &&
apicula/.venv/bin/python3 m26_loc_syntax.py 'INS_LOC "myff" R12C11;'
apicula/.venv/bin/python3 m26_gate_probe.py J   (or K)

## 2026-12-09 (cont.) — M27: the LW source layer is DECODED (entries = CLK2 pips); the "frozen bit-counter" narrative is FALSIFIED (receiver FSM cycles under tie-0)

Two independent breakthroughs in one session: the long-wire entry mechanism
(closes M18a/b) and the receiver-side truth (retires the M15 tie-0 dread).

### 1. CLOCK_LOC cracked (floorplanner-binary string mining)
- Syntax: `CLOCK_LOC "<net>" BUFS[n];` / `... BUFS[n] = CLK|LOGIC;`
  (bracket form required; `BUFS0` bare = syntax error; grammar strings came
  from `strings IDE/bin/floorplanner`: `CLOCK_LOC "%1" %2;` / `"%1" %2 = %3;`).
- Input PORTS rejected (CT1020 "port does not support CLOCK_LOC") — the
  constrained net must be INTERNAL.
- Trap: constraints resolve against the SYNTHESIZED netlist — unloaded nets
  are optimized away first (CT1135 "can't find object"); every constrained
  net needs a real load. (Also: dedicated SSPI pins refuse outputs, PR2017.)

### 2. The entry mechanism (M18 a/b closed)
- doc/longwires.md §E matrix VERIFIED against GW1N-2 chipdb: rows = the
  UNK153-169 wires (clknames 153-169), columns = the 16 central source muxes
  (LW0-7 = LWT0-7 @ ttyp 82/81; "lines 40-47" = LWB0-7 @ ttyp 83/84 — the
  doc's cell-type description matches tile-for-tile). Row 154 has X at LW0/LW1
  but not LW3; chipdb LWT0/LWT1 list UNK154, LWT3 does not. Exact match.
- UNK153-169 have NO pip drivers chip-wide (pips, clock_pips, alonenode,
  alonenode_6, bel portmaps all scanned; FSE fully parsed — no dropped
  tables). => they are HARDWIRED entry nets.
- Entries are CLK-pip outputs (doc: "CLK2 are the entry points"):
  * UNK164 ≡ db(7,0) (R8C1) CLK2 — STRONG: stock programs the one-way chain
    rPLL CLKOUTP (R1C1_F7) -> N82 -> W24 -> R8C1_CLK2 -> DEAD END (zero
    consumers; R8C1 has zero flops, ttyp 53); the BUFS[0] oracle run programs
    the same pip (R8C1_CLK2 <- X02). => stock's LWT0 carries rPLL CLKOUTP!
  * UNK168 ≡ db(9,8) (R10C9) CLK2 — MEDIUM: oracle probe_map (source flop
    INS_LOC @ db(9,18), CLOCK_LOC nn1 BUFS[1]=LOGIC) + no-constraint baseline
    diff: exactly two constraint-driven CLKx appear, R10C9_CLK2<-X01 and
    R19C8_CLK2<-R18C8_S24; selections LWT1<-UNK168, LWT2<-UNK157.
  * UNK157 ≡ db(18,7) (R19C8) CLK2 — MEDIUM (same run, source @ db(15,8)).
- UNK selection is REACHABILITY-driven: BUFS[n] -> LWTn identity holds 8/8
  (campaign), but the UNK picked varies with source placement (164/165 in the
  first campaign; 168/157 in probe_map).
- Stock fanout state (BIT-VERIFIED, db(0,9) ttyp145 + db(9,9) ttyp82):
  LWT0->BR0; LWT2->TL2/TR2; LWT3-7->TL3-7/TR3-7/BL3-7/BR3-7; LWT1->NONE.
  Stock LWT sources: LWT0<-UNK164, LWT1<-UNK163, LWT2<-UNK167.
- NEW structure found: SS00/SS40 fabric-feed pips exist at 120 top-row tiles
  (SS00 <- {C7,F6,F7}, SS40 <- {C6,F6,F7}) — NEVER set in stock. And
  LWSPINETL<->TR cross-pips at db(0,9).
- Zero-flop stock CLKx-programmed cells (entry candidates for UNK163/167):
  R1C11 CLK0<-X04 + CLK1<-R1C13_W24, R19C20 CLK2<-X03, R8C20 CLK2<-X04,
  R12C20 CLK2<-R12C18_E24, R19C10 CLK1<-R19C8_E24, R10C1 CLK0<-R8C1_S24,
  R4C2 CLK0<-GB00 (clock-tree feed, ambiguous).

### 3. The receiver truth (M15 tie-0 dread retired)
- R16C8/R16C9: 12x DFFCE, CLK0/1/2 <- GB00 (SCLK domain, M23-proven),
  CE0/1/2 <- VCC (always enabled), CLEAR = LSR0/1/2 <- LB21 (UNIQUE exact
  match, bit-verified). R16C10: LSR0/1<-LB21, CE0/1<-W212.
- DFFCE model (cells_sim_pruned.v): `always @(posedge CLK or posedge CLEAR)
  if (CLEAR) Q<=0` — CLEAR is ACTIVE-HIGH => tie-0 = clear never asserted
  = BENIGN. The M15-M26 "counter frozen under tie-0" story was wrong.
- D-cone leaf analysis (all 48 receiver LUT input pins): 15 FLOP leaves +
  29 LUT leaves + 3 const-VCC pins (unused F6/F7) + 1 flop-fed pin
  (R16C9_A3 <- ... <- R19C18_Q6). ZERO floating.
- SIM with extended probes (m_simchain now watches all 12 receiver flops):
  under the same 5 SPI frames, W2-postspi edge counts: R16C8_Q0..Q5 =
  21/20/20/19/18/17, R16C9_Q3=22, Q4=16 — THE RECEIVER FSM CYCLES.
  R16C9_Q0/Q1/Q2 stay at 0 => M11's "bit counter" identification was wrong;
  those three flops are not the counter. SI pad (R19C18_IB) cone reaches
  receiver pins (10 wires) ✓.
- Consequence: the LB-class decode is no longer "critical path to a frozen
  counter" — it is "make the LSR/CLEAR steering faithful". LB21's real-hardware
  source is one of the stock LW chains; candidate: LB21@cols6-9 <- LBO0@col7
  <- LT01@col7 <- hardwire col%4 <- SS00 spine2 <- (TL-quadrant attribution
  per doc §B tap-membership rule) <- TL2 <- LWT2 <- UNK167 <- entry TBD.

### 4. Remaining scoped work (M28+)
- Map UNK163/UNK167 -> entry cells: oracle campaign over the zero-flop
  candidate cells (INS_LOC source flops there; baseline-diff the CLKx);
  or reason from the §E matrix + UfbIns structure.
- Verify the TL-quadrant attribution for the col-7 tap (LB21 feed).
- Characterize the receiver FSM (12 flops, LUT INITs decoded: R16C8_LUT4_0 =
  I1&I0-style ANDs; full FSM extraction = next dig).
- What do R16C9_Q0/1/2 actually compute (INITs 55a8/6ccc/7788)?
- LWT1 anomaly: mux selects UNK163 but NO fanout connects LWT1 anywhere —
  where does its signal go? (Possibly irrelevant: unused selection.)

### Falsified/dead-end log (this session)
- rPLL structural instantiation: EX0312 at elaboration (Education library
  lacks the resource) — oracle reproduction of stock's PLL->dcs topology
  impossible on this install.
- Stock oscillator site (named R5C1 = IO L5) not bonded per the Education
  QFN48XF package table (CT1135/CT1113) — OEM tool had a fuller DB.
- "UNK entries = LUT pins of db(9,18) (UfbIns cell)": stock shows no
  non-mirror pin drivers there — rejected as stated; UfbIns for GW1N-1P5C
  is the UserFlash table (records 58-89 = DIN wires at cell (9,18)).
- "Stock LW sources = OEM LUTs in the center band": center-band tiles have
  ZERO LUT/flop instances in stock — rejected.
- probe_M (first CLOCK_LOC design) degenerated: unloaded constrained nets
  got optimized away (q0/q1 became combinational copies of d). Lesson:
  constrain nets with loads.
- M11 "bit counter = R16C9_Q0/Q1/Q2": falsified by simulation (they never
  toggle; other receiver flops cycle).

### Artifacts
work/oracle/probe_{M,M_base,BUFS0..BUFS7}.fs(+_unpacked.v); tools/m27_lw_diff.py,
m27_bufs_map.py; m_simchain.py receiver probes + corrected verdict notes;
m_lwmap.py print-bug fix. Repro: cd tools && source gowin-env.sh &&
apicula/.venv/bin/python3 m27_bufs_map.py 0   (etc.)

## 2026-12-09 (cont.) — M28: the receiver FSM is DECODED — a gated SI deserializer (2-bit phase counter + 6-stage shift register), verified edge-by-edge

M27 proved the receiver flops cycle; M28 extracts WHAT the FSM computes.
New tool `tools/m28_fsm.py` (extract / trace / verify).

### 1. Cone extraction (extract mode) — 31 cells, fully cross-tile
Backward cone from the 14 state flops = **14 DFFCE + 15 LUT4 + 2 IBUF**,
spanning THREE tiles: R16C8, R16C9, R17C14. Control nets all uniform:
CLK←GB00 (SCLK, M23-proven), CE←VCC, CLEAR←LSR←LB21 (tie-0). External input
to the whole cone = **SI only** (R19C18_IB); CSN does NOT reach it.
- **MUX2/SEL cascade is a dead artifact**: every SEL ties VCC (MUX2 always
  passes I1) and NO flop D is driven by an `OF` net — the LUT5-style cascade
  outputs are dead ends. The FSM is pure LUT4+flop.
- Cross-tile combinational hubs: R16C9_LUT4_6 and R17C14_LUT4_2 feed the
  next-state logic of the OTHER tiles (LUT-out -> routing -> neighbor LUT-in).

### 2. The X-loop and the power-on-reset workaround (trace mode)
First clean run stuck at `x`: the 5 core flops (R16C9_Q0/1/2, R17C14_Q0/1)
form a CLOSED X-loop. Probe evidence (t=1 and mid-frame): the ONLY X inputs
are the state-Q bits themselves — every non-state LUT input (VCC, LB21=0)
is valid. So the NETLIST is clean; the X is a **sim clock-tree startup
transient** (GB00 x->1 before routing settles) capturing X into the regs.
DFFCE CLEAR is active-high and INIT=0, so the intended power-up state is
all-zero. Workaround in the TB: force the 14 state Q nets AND their D nets
(R16C8_F0-5, R16C9_F0-4, R17C14_F0/1; R16C9_F5 skipped = VCC-driven) to 0
for the whole pre-frame window (0-31us), then release. Regs capture a valid
0 through the transient; the FSM then runs from its intended INIT=0 state.
This is a FAITHFUL sim technique (matches bitstream INIT=0), not a design
change. (Side note: $time reports in ps here — trace t column is t//1000 ns.)

### 3. Verified FSM model (verify mode) — 80/80 edges, 0 violations
Replaying the extracted relations against the captured trace:
- **R17C14 = 2-bit up-counter**: Q1'=!Q1 (toggle, LUT4_1=3c3c -> !I1),
  Q0'=Q0^Q1 (LUT4_0=5fa0 -> I0^I3 with I1=I2=VCC). Sequence {Q0,Q1}:
  00->01->10->11->00 (period 4). Q1 = LSB.
- **R17C14_LUT4_2 = Q0&Q1** = "count==3" pulse Y, every 4th edge; Y is the
  cross-tile input to R16C9's next-state LUTs.
- **R16C8 = 6-stage shift register**: Q0'=R16C9_Q3&Z, Qk'=Q(k-1)&Z (k=1..5).
  Trace shows a single `1` walking Q0->Q5.
- **R16C9_Q3 = SI delayed 1 edge** while Z=1 (LUT4_3=a0a0 -> I0&I2 = SI&Z).
- **R16C9_Q4 = R16C8_Q5 delayed 1 edge** while Z=1 (LUT4_4 = R16C8_Q5&Z).
- **Z = R16C9_LUT4_6 = NOR(R16C9_Q0,Q1,Q2, LB21)** (INIT=0001) — the gate.
So the receiver is a **gated SI deserializer / delay line**: SI -> (1-edge
delay R16C9_Q3) -> 6-stage R16C8 shift register -> tap R16C9_Q4, with a
free-running 2-bit SCLK phase counter (R17C14) whose count==3 pulse Y feeds
the R16C9 control LUTs.

### 4. KEY faithfulness finding — tie-0 is NOT benign on the data side
M27 retired the tie-0 dread on the grounds that DFFCE CLEAR is active-high.
That is true for the CLEAR lines but INCOMPLETE: **LB21 also feeds the Z
detector (R16C9_LUT4_6.I3)**. Z gates the shift register and the SI capture.
With LB21=0, Z=NOR(Q0,Q1,Q2)=1 (shift always enabled). In real hardware
LB21 carries the stock LW-chain signal (M27: ...<-LWT2<-UNK167<-entry), so
Z=NOR(Q0,Q1,Q2,LW) — the LW line can DISABLE the receiver. The tie-0
therefore changes receiver BEHAVIOR, not just the (inactive) CLEAR lines.
"Retire tie-0" is upgraded from faithfulness-nice-to-have to REQUIRED for a
faithful receiver sim.
- R16C9_Q0/Q1/Q2 stay 0 under tie-0 + this stimulus: their next-state LUTs
  (55a8/6ccc/7788) have the all-zero state as a near-fixed-point (they need
  Q2/Q1 or the LUT4_4=shift-tap term to move). M11's "bit counter" guess is
  confirmed DEAD here; full activation likely needs the real LW signal.

### Falsified / dead-end log (this milestone)
- "MUX2 cascade is part of the FSM": falsified — SEL=VCC, no flop consumes
  an OF net; pure artifact.
- "the receiver X's mean a floating netlist input": falsified — mid-frame
  probe shows only state-Qs are X; netlist is clean.
- "force/release on the Q nets fixes the X": insufficient — the flop REG
  still captures X during the transient; forcing the D nets is what works.

### Artifacts
tools/m28_fsm.py (extract/trace/verify); work/stock/m28_trace.log; TB in
work/stock/simpolicy__m22_flat/tb_m28trace.v. Repro: cd tools &&
apicula/.venv/bin/python3 m28_fsm.py {extract,trace,verify}.

## 2026-12-09 (cont.) — M29: tie-0 triage — UfbIns mapping dead; CSN is the leading LB21 source; tie-0 likely already faithful

Attacked M28's "retire tie-0" (UNK167→entry mapping).

- **UfbIns/doc mapping FALSIFIED**: longwires.md says UfbIns record=UNK−104 =
  LW entry. Parsed vendor GW1N-1P5C.dat ($GOWINHOME/IDE/share/device/, partType
  1 = FNIRSI die) via dat_parser.Datfile: records 53–64 are UserFlash (UNK157→
  (-1,-1,-1) null; UNK163/164/167/168→(10,19,·)=db(9,18)/R10C19 DIN). Confirms
  M27: UfbIns = UserFlash, NOT LW entries.
- **CLK2 LW-entry shortlist** (doc: "CLK2 are the entry points"; LWT1←UNK163 has
  no fanout=dead, so only UNK167←LWT2→LB21 matters). Stock CLK2-programmed cells:
  R19C20←**CSN** (pad), R8C20←R6C16_Q3 (state flop, not self-ref), R12C20←
  R16C17_Q0 (DFFRE, D=VCC but sync-RESET=LSR0/CE-gated = control signal).
- **Leading hypothesis: UNK167 = R19C20 = CSN** (textbook SPI gate). R12C20
  (a reset/control signal) and R8C20 (state flop) less likely.
- **Functional-equivalence**: sim SCLK only toggles during frames (CSN low). For
  CSN-gated SCLK, LB21=CSN and LB21=0 give IDENTICAL receiver behavior (during
  transfers CSN=0→Z=NOR(Q0,Q1,Q2); between frames no SCLK edges). None of the 3
  candidates is a free-running toggler. → M28's "tie-0 REQUIRED" alarm DOWNGRADED:
  tie-0 is likely already faithful; residual risk = a free-running LB21 (ruled out
  for these 3 candidates).
- **Not done**: BUFS2 oracle (M27) picked UNK164 for LWT2 (reachability), so
  existing data doesn't resolve UNK167. Definitive map needs an oracle placement
  search (source near candidates + CLOCK_LOC BUFS[2]) or bitstream LW-pip analysis.

Falsified: "UfbIns=UNK−104 gives LW entries" (UserFlash); "R16C17_Q0 free-running"
(DFFRE sync-reset control). No new artifacts; repro = Datfile on GW1N-1P5C.dat.

## 2026-12-09 (cont.) — M30 (scoped): PLL attr codes 107/108 are an unmapped gap in pll_attrids

Chasing the "Unknown attr name for table: PLL code:107/108" the unpacker prints
on every stock run.

- Source: gowin_unpack.py parse_attrvals() -> get_attr_name(attrname_table,
  code, "PLL"). attrname_table = attrids.pll_attrids.
- pll_attrids has 'PLLREG0':106 then jumps to 'A_IDIV_SEL':109 — codes 107/108
  are simply ABSENT from the table. The stock rPLL sets those fuses, so the
  lookup misses and prints "Unknown".
- Secondary defect spotted: parse_attrvals does res[get_attr_name(...)] = val;
  for an unknown code get_attr_name returns '', so ALL unknown attrs collapse
  under the single key '' (last value wins). Any 107/108 value is effectively
  dropped from the decoded attr dict.
- Status: names for 107/108 NOT resolved this session (candidate identities
  unconfirmed; the chipdb logicinfo gives (code,val) but no names, and the
  vendor attr list isn't extractable from this Education install). Logged as a
  known cosmetic gap — it does not affect the decoded design logic (the rPLL
  is a forced blackbox in sim), but it should be named before any PLL-reconfig
  work. Resolution path: upstream apicula attrids, or bench/oracle PLL sweep.

No code change; no new artifacts. Next: either resolve 107/108 upstream or
pivot to BSRAM BLKSEL pips / PLL-input attribution.

## 2026-12-09 (cont.) — M31: LW trunk is SOURCE-LOCATION-DEPENDENT; UNK167 = CSN trunk

Closed the M29 "UNK167 <- entry TBD" as far as the oracle can take it.

- **Pinout decodes the SPI pads** (chipdb pinout GW1N-2/QFN48XF): pin23=IOB18A
  =**SSPI_CS_N**, pin24=IOB18B=SI, pin16=IOB5A=SCLK, pin17=IOB5B=SO. CSN is a
  BOTTOM-edge (IOB18) pad.
- **CSN/SI/SCLK/SO are DEDICATED SSPI pins** — oracle PR2017 "cannot be placed
  ... dedicated pin (SSPI)". So CSN reaches fabric via fixed SSPI routing and
  cannot be used as a general-IO probe source. (This is itself evidence CSN has
  a special path, consistent with the LW-entry role.)
- **NEW: trunk selection tracks source location.** Same BUFS[2], probe flop's
  clock/data pins moved:
    left  (clk=9  IOL12, d=14)   -> LWT2 <- UNK164   (M27 campaign)
    right (clk=27 IOR17, d=29)   -> LWT2 <- UNK157
    bottom(clk=20 IOB9,  d=21)   -> LWT2 <- UNK157
    stock                        -> LWT2 <- UNK167  (distinct 3rd trunk)
  So the UNK trunk the router picks ENCODES the source's physical region.
- **UNK167 is unreachable from any general left/right/bottom-middle pin.** The
  only untested region is the bottom-right corner (IOB18) = the dedicated-SSPI
  area where CSN lives. Stock R19C20_CLK2=CSN (bottom-right corner entry, M29).
- **Conclusion (strong, not bit-proven): UNK167 <- CSN.** LB21's source is CSN.
  Direct entry-cell proof is blocked by the dedicated SSPI pins; recorded as a
  hypothesis-grade result with the location-dependence evidence chain.
- Tie-0 status unchanged from M29: for CSN-gated SCLK, LB21=CSN and LB21=0 are
  behaviorally identical during frames (CSN low) and idle (no SCLK edges), so
  the sim's tie-0 remains faithful. Retiring tie-0 to drive CSN is cosmetic.

Tool: tools/m31_csn_lw.py (location probe; args <BUFS_n> <clk_pin> <d_pin>).
Artifacts: work/oracle/probe_{RIGHT,BOT}_BUFS2*.fs(+_unpacked.v).
Repro: source tools/gowin-env.sh; python3 tools/m31_csn_lw.py 2 27 29.

## 2026-12-09 (cont.) — M31 addendum: empirical tie-0 probe (opt-in), force-based check inconclusive

Added opt-in hooks to m28_fsm.py: M28_CSN_GATE drives the 3 tie-0 LB21 nets
(R16C8/R16C9/R17C14_LB21) to CSN (R19C18_IA) instead of 0; M28_TRACE redirects
the trace log so the tie-0 baseline is never clobbered.

Result: the CSN-gated trace is near-identical to tie-0 (first 10 sampled rows
match bar one post-reset startup sample) but trips 3 FSM relations and diverges
sporadically later — the signature of `force`-driving artifacts on the netlist
wires, not a genuine behavior change. Baseline re-verified 80/80 after the
edits (default behavior unchanged; hooks are env-gated).

Authoritative result remains M29's analytical equivalence: during a frame CSN=0,
so LB21=CSN and LB21=0 give identical Z and identical shift. Tie-0 is faithful
for CSN-gated SCLK. Retiring tie-0 is a custom-bitstream task (drive the
receiver gate from CSN), not a stock-sim change.

## 2026-12-09 (cont.) — M32: PLL-input attribution — the stock rPLL carries ZERO design config; it ran on defaults + (hypothesized) dedicated input

Closed the M20 "PLL INPUT side" open question as far as static bitstream
forensics can, with one hypothesis-grade residue explicitly tagged.

### Findings (all reproduced by tools/m32_pll_attrs.py)
1. **Fabric clock input: zero (re-verified, current chipdb).** All three input
   muxes @(0,0) — CLK0 (CLKIN), CLK1, CLK2 (CLKFB) — have 28 sources each
   (GB00-70, LB01/11/21/41/51/61/71, E/W/N/S241/242, X01-04, VCC) and **0 used
   bits of the 11-bit union region**. Only the VCC default matches. The stock
   routes no fabric clock into the PLL. (Confirms M20.)
2. **Design-specific PLL config: zero.** The attr region decodes to exactly
   PLLREG0=3, CODE107=3, CODE108=3 — all in the 104-108 regulator-trim band.
   Differential vs three independent probes (probe_M, probe_M_base, probe_BUFS0):
   **identical attrs in every bitstream** — always-on boilerplate, not design
   fuses. No IDIV/FBDIV/ODIV/BYPASS/INSEL/SELIN/CLKMUX fuses are set anywhere.
   M30's 107/108 gap is now characterized: boilerplate regulator trims (values
   3/3), not design parameters; the attrids naming gap stays cosmetic.
3. **The emitted rPLL instance is a phantom.** parse_tile_ emits the RPLLA bel
   unconditionally, so EVERY GW1N-2 bitstream — including trivial probes — emits
   the same `rPLL PLL_0` with the same pin attaches. M19's "stock carries a real
   rPLL primitive" is qualified: the instance carries zero design information.
4. **Tile (0,0) full census: 98 set bits, all explained.** 79 pip-region +
   13 CFG/GSR flags + 3 PLL trims + 3 col-4/5 always-on bits (2 double-counted
   in the pip region). M20's "19 leftover = PLL attr region" refines to: the
   rows-2-3 cluster is CFG/GSR config flags (nameable — including
   **SSPI_AS_GPIO=1**, corroborating M28-M31's SSPI-pins-released-to-fabric
   receiver), and the only PLL-attr content is the 3 boilerplate trims. No
   hidden config: extra_slots empty, header/footer standard, zero unexplained
   bits. (PLL RESET/RESET_P nets are FLOATING — R1C2_F5 undriven.)
5. **No dedicated PLL clock-input pin exists in the package.** QFN48XF's only
   PLL pins are LPLL_T_FB (pin 2, IOL4A) / LPLL_C_FB (pin 3, IOL4B) — feedback.
   Exactly one rPLL chip-wide, @(0,0). Geography: PLL db(0,0), FB pins db(2-3,0),
   25 MHz osc site db(4,0) — one column-0 clock strip.
6. **But the design DOES route PLL outputs — design-specific.** Stock vs probe
   clock_pip differential: probes select NO PLL-family spine source; stock
   selects 5: SPINE18/26<-TRPLL0CLK1 (rPLL F5/CLKOUTD3), SPINE21/29<-TRPLL0CLK2
   (F6/CLKOUTD), P46A<-TRPLL0CLK0 (F4/CLKOUT, dcs @(9,10)). Consumers:
   GB20 (F5) = 77 clock-pin consumers incl. IDDRC x15 (ADC data capture) +
   BSRAM x4; GB50 (F6) = exactly ONE: **ODDRC:R5C1_ODDRC_B — the ADC-forward
   clock ODDR at the oscillator site itself**; GB60 (F4 via P46A) = R4C11
   column tap. The acquisition-critical domains are PLL-derived.

### The tension and its resolution
GB20/GB50 are load-bearing (capture + ADC-forward), yet the PLL has no fabric
input and no config fuses. The only consistent explanation: **dedicated
hardwired input (no fuses — consistent with zero mux bits) + power-on default
dividers.** HYPOTHESIS H-PLL-OSC (hypothesis-grade): stock rPLL CLKIN <- the
adjacent 25 MHz oscillator site via the same site-hardwired dedicated path
pattern M25/M26 proved for the dcs muxes (IOL5A IBUF-out -> P37B/P47B only);
dividers at defaults. Ruled out: OEM config hidden elsewhere (all 98 bits
accounted; attr fuses are the only config locus). NOT provable from bits —
dedicated paths have no fuses by definition.

### Implications for the custom bitstream
- Do NOT replicate the stock's zero-config PLL: it is an OEM quirk and not
  bit-provable; a design relying on power-on defaults is fragile.
- If the custom design needs PLL clocks: the attr fuse locus is known exactly
  (tile (0,0) attr region via logicinfo('PLL')/shortval[50]['PLL']); the
  Education tool cannot instantiate an rPLL (EX0312), so bits would be
  hand-written — unvalidated. Prefer avoiding the rPLL: every domain can be
  derived from pads/osc via already-decoded fabric mechanisms (BDCLK injection
  M24/M26, CLK2-pip LW entries M27, dcs only where site-hardwired M25/M26),
  and the stock's spine/dcs selection bits are known and re-programmable.
- Stock clock-tree topology for replication: GB70<-osc(dcs hardwire), GB20<-
  CLKOUTD3(spine), GB50<-CLKOUTD(spine->osc-site ODDR), GB60<-CLKOUT(dcs).

### Resolution paths for H-PLL-OSC
- Vendor docs: GW1N-2 rPLL power-on default dividers + dedicated input topology.
- Bench: rate-fingerprint GB20/GB50 vs the 25 MHz osc (M25 gated-clock idea).
- Full-license toolchain: synth a real rPLL design, diff its attr bits vs
  stock's boilerplate — proves what "configured" looks like.

Repro: cd tools && apicula/.venv/bin/python3 m32_pll_attrs.py

### M40 addendum (2026-12-10): SUPERSEDED IN PART — the config surface was next door
This entry's core claim ("ZERO design config") holds only for **tile (0,0)**.
The stock rPLL configuration lives on the adjacent tile **(1,0)/ttyp-88** —
a zero-bel routing/config tile whose 1351-row native PLL attr table the
unpacker never consulted (bel-gated decode blind spot since M4). Stock's
(1,0) carries 103 attr bits decoding to INSEL=CLKIN0, IDIV÷1, FBDIV×2,
FBSEL=CLKFB3, DIVA-D stages, pump trio — round-trip exact (see M40).
"Attr fuse locus = tile (0,0)" above is FALSIFIED; H-PLL-OSC's
"power-on defaults" half is falsified too (dividers ARE programmed);
its "dedicated input" half is FUSE-PROVEN (INSEL=CLKIN0). Full record: M40.

## 2026-12-09 (cont.) — M33: BSRAM control-surface map — "BSRAMSEL 20 dead nets" CLOSED (static block-select); rate-crossing memory architecture pinned

The M14 census item "BSRAMSEL 20 — floating BLKSEL* inputs, real gap" is
resolved: not a functional gap. And the dig produced the full control-plane
map of the memory subsystem. Tool: tools/m33_bsram_ctrl.py (map|pips).

### 1. Root cause of the 20 nets
They are macro-internal alias nets (M7 emission-gap class): BLKSEL2/A2/B0/B1/B2
x 4 BSRAMs, whose physical wires are the CE/LSR muxes of the macro's aux tiles
(db row 9 cols +1/+2 per macro; alias map work/stock/bsram_alias_map.json).
- Stock DOES program those muxes — design-specifically: census vs probe_M
  differs in 39/48 (probe leaves the BSRAM tiles entirely empty). Selections:
  W212 x4 (main CE2/LSR2), E211 x6 (aux1 CE0/CE2/LSR2), E212 x4+ (aux2 CE0/CE1),
  N212/E271/X05/X06 singles (non-BLKSEL CE1s).
- But W212/E211/E212 are LW trunks with NO pip drivers anywhere chip-wide
  (hardwired class, like UNK153-169/M27), and their wire2global ROOT wires
  (R10C4_W21, R10C2_E21, ...) are undriven -> VSS rails.
- Net result: ALL 36 BLKSEL pins (9 x 4 BSRAMs) resolve to VSS/0. Static block
  select — exactly the vendor pattern documented in apicula/doc/bsram-fix.md
  ("connect BLKSEL[2:0] to constants ... decoder manipulates the Clock Enable
  port"). The dynamic behaviour lives in CE/CLK pins instead (next section).
- Census impact: BSRAMSEL class retires from the dead-net list (explained,
  benign). m_capture's amap forcing already made sim faithful (BLKSEL=0).

### 2. Naming trap (method note — cost one confusion cycle)
pip-table source names are LW segment names (W212); netlist RHS shows the
LOCALIZED ROOT name (R10C4_W21) via chipdb.wire2global: inter-tile regex
([NESW])([128]\d)(\d) -> direction+num kept, segment digit dropped, position
wrapped to the root tile. Same match, two namings. An apparent "pip says E212
but netlist says E21/VSS" contradiction is NOT one — compare through
wire2global before declaring discrepancies.

### 3. Full BSRAM control-surface map (the payoff)
Common: BLKSEL* = VSS; RESET/RESETA/RESETB = VSS; WRE/WREA = VCC (all four).
- BSRAM_0/3 (capture buffers): CLKA=CLK traces to the rPLL F5 net (FLOAT =
  blackboxed rPLL pin; PLL-rate domain, M22/M25 chain) — WRITE at PLL rate.
  CLKB traces to IBUF:R5C1_IBUF_A.O — the 25 MHz osc pad net — READ at system
  rate. This CONFIRMS M25-H1 at pin level (was: component-graph inference).
  CE/CEA = LUT4 gates (R13C2_LUT4_3 / R11C17_LUT4_1); CEB = LUT4 gates
  (R11C2_LUT4_7 / R9C17_LUT4_7); OCE/OCEA = VCC; OCEB = VSS (asymmetry noted,
  unexplained — how read data exits needs a DOB-consumer census).
  => classic rate-crossing buffer: fast write, slow read.
- BSRAM_1/2: CLKA=CLK = LUT4:R4C13_LUT4_7.F (ONE fabric LUT clocks BOTH —
  shared fabric-generated clock); CLKB = DFFRE:R16C17_DFFE_0.Q (flopped);
  CE/CEA = DFFSE:R12C7_DFFE_0.Q (flopped enable); CEB = VCC (BSRAM_1) /
  FLOAT(R12C13_LB71) (BSRAM_2, known LB LW-class dead net); OCE/OCEB = VCC.
  => second buffer pair with fully fabric-generated clock/control — plausibly
  the MCU-interface side (HYPOTHESIS, untested).

### 4. Custom-bitstream implications
- BLKSEL: tie low (stock-faithful) or drive a decoder of your own if dynamic
  block-select is ever wanted; no special routing involved.
- Capture-path replication: CLKA <- PLL-rate clock (or any sample-rate clock),
  CLKB <- system clock, CEA/CEB <- arm/window gating. The stock gate LUTs are
  identified (R13C2_LUT4_3, R11C2_LUT4_7, R11C17_LUT4_1, R9C17_LUT4_7); their
  INIT/input cones = exact window semantics if wanted (queued).
- The BSRAM_1/2 clock generation (R4C13_LUT4_7, R16C17_DFFE_0, R12C7_DFFE_0)
  is queued: what rate/phase do the fabric-generated clocks produce?

Repro: cd tools && apicula/.venv/bin/python3 m33_bsram_ctrl.py map
                apicula/.venv/bin/python3 m33_bsram_ctrl.py pips

## 2026-12-09 (cont.) — M33 addendum: capture-window gating decoded to flops; BSRAM_1/2 live in the SCLK domain

Follow-up queued at M33: decode the CE-gate LUTs. Done (INIT convention
I0=LSB re-confirmed against M26's 8888=I0&I1 anchor):

### Gate functions (exact)
- BSRAM_0 CEA (R13C2_LUT4_3) = I2 & (I3 | I0)   [INIT 0x3300; I1 don't-care]
- BSRAM_0 CEB (R11C2_LUT4_7) = I2 & (I3 | I0)   [INIT 0x3300; same shape]
- BSRAM_3 CEA (R11C17_LUT4_1) = I3              [INIT 0x0f00; buffer]
- BSRAM_3 CEB (R9C17_LUT4_7)  = I1              [INIT 0x0c0c; buffer]
- BSRAM_1/2 write-clock LUT (R4C13_LUT4_7) = I1 | I3 [INIT 0xffc0]

### The shared window flops (the real state)
- **DFFPE:R13C4_DFFE_2** — CLK = rPLL F5 net (**PLL-rate domain**); feeds
  BSRAM_0-CEA (as I3) and BSRAM_3-CEA (directly). D/CE further LUT-gated
  (R13C4_LUT4_2 / R13C5_LUT4_1); PRESET floats on LB11 (known LW class).
- **DFFCE:R8C3_DFFE_4** — CLK = **osc IBUF pad directly (25 MHz system
  domain)**; feeds BSRAM_0-CEB (as I3) and BSRAM_3-CEB (directly). D/CE
  LUT-gated (R8C3_LUT4_4 / R8C3_LUT4_5); CLEAR floats on LB11.
  => capture-window state is REGISTERED IN BOTH DOMAINS (PLL + osc): a
  textbook clock-domain-crossing handshake between the fast write side and
  the slow read/system side. Consistent with M7's arm-write protocol
  (0108/0203/0600/0700/08AD) and the one-buffer-then-halt pathology
  (window state machine, not BLKSEL — which is static, M33).

### BSRAM_1/2 = the SCLK-domain pair (MCU-interface hypothesis strengthened)
- CLKB = DFFRE:R16C17_DFFE_0.Q with **CLK = SCLK-pad IBUF (R19C5)** and
  **D = VCC** -> Q sets on first SCLK edge, held/cleared via LUT-gated RESET
  (R16C17_LUT4_1): an SCLK-derived gated clock, not a free-running one.
- CE/CEA = DFFSE:R12C7_DFFE_0.Q (CLK floats on LB01, D/CE/SET all LUT-fed).
- Write clock = R4C13_LUT4_7 (I1|I3; inputs from R4C13_LUT4_3, R5C12_LUT4_3,
  R5C13_LUT4_6 — cone not chased).
  Everything here sits in/around the SPI clock domain: consistent with these
  two buffers being the MCU-command/readback side rather than acquisition.

### Queued next (memory thread tail)
- D-cones of the two window flops back to the SPI receiver/arm registers
  (exact window open/close semantics; would explain halt-pathology timing).
- R4C13 clock-LUT input cones (BSRAM_1/2 write-clock shape).
- DOB consumer census on BSRAM_0/3 (OCEB=VSS asymmetry: how read data exits).

Repro: cd tools && apicula/.venv/bin/python3 m33_bsram_ctrl.py map

## 2026-12-09 (cont.) — M34: window-gating cones traced to the SPI command stream; readout path found (Q-lanes -> MUX2 cascade -> SO); CEB root sits on the LW layer

The three queued memory-thread items, done. Tool: tools/m34_window_cones.py
(cone|dob|all; reach() BFS with ARM/RX/PAD anchors — note: MUX2 cells are
treated as terminals by reach(), use chain-style tracing through them).

### 1. CEA window flop (DFFPE:R13C4, PLL domain) — cone = the command cluster
BFS (600-cell budget, stopped) reaches:
- 3 of 5 ARM flops: R13C8_Q4, R14C8_Q2, R15C9_Q0 (R15C9_Q2/R14C9_Q3 not
  reached within budget — absence is NOT evidence),
- 12 of 14 SPI-receiver flops: R16C8 x6, R16C9 x4, R17C14 x2 (M28 FSM),
- pads: SI (R19C18_IBUF_B) + the two gate pins R19C7_IBUF_B (IOB7B) and
  R1C20_IBUF_B (IOR1B) — the M14 gate40/gate10 inputs.
=> capture-window state is driven by the SPI command stream + gate pins,
   exactly as the arm-write protocol (0108/0203/0600/0700/08AD) implies.

### 2. CEB window flop (DFFCE:R8C3, osc domain) — small CLOSED cone, roots on LW
Only 30 cells / 12 registers (column-3 cluster R7C3/R8C3/R9C3), terminals =
VCC + exactly three LB11 nets (R7C3_LB11, R8C3_LB11, R9C3_LB11) — the known
"undriven-at-source" LW class (M25 census; LB emission gap). HYPOTHESIS
(hypothesis-grade): the osc-domain window state is fed from the SPI/command
domain through the LW network (a CDC path riding LB11 taps); the bitstream
cannot prove it because LW tap fuses are not emitted by the unpacker.
Resolution path: LW tap-fuse decode (M27 layer) or oracle probe.

### 3. BSRAM_1/2 write-clock LUT (R4C13_LUT4_7, F=I1|I3) cones
Both input cones reach ARM flops + RX flops + 4 pads incl. the 25 MHz osc
(R5C1_IBUF_A) and SI — same command-cluster connectivity. The BSRAM_1/2
fabric-generated clock is SPI-state-derived too (MCU-interface hypothesis
from M33 addendum strengthened).

### 4. DO/readout census — how data leaves the BSRAMs
- Per BSRAM: 66 of 72 DO* pins are dead-end nets (F-lane + macro alias nets,
  zero consumers even counting assign fanout). The M14 "dead DO" classes are
  real dead ends, not tooling gaps.
- LIVE: six Q-lane nets per BSRAM (Q0-Q5), tapped by BOTH DO18-23 and
  DOB0-5 pins, fanning out via routing-channel assigns (E80/W80/N20/N80...).
- SO readout path, netlist-resolved end-to-end:
  R19C5_B5 <- R17C5_S27 <- R17C13_W82 <- R17C12_EW20 <- R17C12_OF5
  <- MUX2:R17C12_MUX2_LUT61 (one stage of the 1296-MUX2 cascade).
  SO OEN <- DFFCE:R16C5_DFFE_0 (receiver-adjacent flop: receiver state
  gates the SPI output tri-state).
- R17C12 MUX2 SEL census: 8 distinct SELs = 5x VCC (static) + 3 dynamic
  (SEL4 <- R17C11_E26 channel, SEL5 <- R17C12_X01) -> partially dynamic
  read-mux. Full tree decode = the M12 read-mux/divider question, queued.
- OCEB=VSS asymmetry: the live Q-lanes are tapped from both DO-bank and DOB
  pin names; which output-register bank OCEB gates is bel-internal — not
  resolvable from the netlist. Noted, not chased.

### Queued next (memory thread tail, shrinking)
- MUX2 read-mux tree decode (which Q-lane carries which sample bit/word when)
  = M12's original question, now with the tree root and OEN located.
- LB11 LW-tap decode for the CEB window root (rides the M27 LW layer).

Repro: cd tools && apicula/.venv/bin/python3 m34_window_cones.py cone
                          apicula/.venv/bin/python3 m34_window_cones.py dob

## 2026-12-09 (cont.) — M35: custom-bitstream plan document + pre-plan addenda (ODDR = clock forwarder; FF headroom correction)

Wrote docs/09-custom-bitstream-plan.md — the consolidated blueprint (stock
architecture, mechanism toolbox, decisions D1-D5, staged plan S0-S6, open-items
register, tool map, risks). Pre-plan addenda established while sourcing it:

### 1. The R5C1 ODDR is an ADC SAMPLE-CLOCK FORWARDER (doc-07 falsified)
Full ODDRC census: exactly ONE in the design — R5C1_ODDRC_B — with **D0=VCC,
D1=VSS** (constant pattern) and CLK = GB50 root = rPLL CLKOUTD (F6). An ODDR
latching 1/0 on rising/falling edges outputs the CLOCK ITSELF. Doc-07's June
guess ("signal generator / DAC") is falsified; M25's "ADC-forward ODDR" naming
stands. The forwarded clock exits at the IOL5B site (oscillator IO pair, B
side). Q0/Q1 nets (R5C1_D1_IOL/R5C1_D5_IOL) have no netlist consumers — the
pad attach is structural IO-tile wiring (like the BSRAM macro class).

### 2. Cell census + live-output complement (flat netlist, authoritative)
MUX2 1296 · LUT4 847 · DFFE 574 · DFFSE 493 · ALU 192 · DFFCE 148 · DFFRE 147 ·
IBUF 55 · DLCE 26 · DLE 18 · IDDRC 15 · DFFPE 10 · BSRAM 4 · OBUF 3 ·
RAM16SDP4 2 · ODDRC 1 · IOBUF 1.
Live outputs = 3: SO (IOBUF R19C5), ADC clock (ODDRC R5C1), one OBUF
(R13C20 ← DFFRE:R12C7_DFFE_4 — role TBD, bench probe). R1C20_OBUF_A and
R5C1_OBUF_B have FLOATING inputs — dead bels, do not replicate.
IDDRC census = 15 instances (8 left C1, 7 right C20) — doc-07's "16+14=30"
superseded (counting-method difference; census authoritative).

### 3. FF-headroom correction (matters for S5 scoping)
Doc-07's "~879 FF / ~49% free" was computed on the M5-era netlist. Current
census: 1372 FF-class instances (574+493+148+147+10) + 44 latches. The delta
vs doc-07 is EXACTLY the 493 DFFSE instances — the M5-era unpack missed that
class. If the 1728 capacity figure is right, FF headroom is ~21%, not ~49%.
LUT headroom stands (847 LUT4 + 192 ALU match doc-07 exactly). Flagged in the
plan (D4/S5/R6) with "confirm FF capacity vs datasheet" as a register item.

### 4. nextpnr PLL support (D1b input)
Vendored nextpnr-himbaechel gowin arch KNOWS rPLL/RPLLA (constids.inc X(rPLL)/
X(RPLLA); gowin.cc id_rPLL/id_PLLVR bel-type handling). Full place/route/config
on GW1N-2 untested — logged as S1b investigation item.

The plan document is the living deliverable; S0 (hardware verification bundle)
is the first execution stage and needs David's bench/MCU-project access.

## 2026-12-09 (cont.) — M36: plan review Q&A — capacity resolved via chipdb census; mode-bitstream library adopted as D6

David reviewed docs/09 and asked three questions + one architecture idea. All
captured in the plan (headroom section, D6, §9 improvement menu, register, R6).

### 1. "Are we still bodging the arm/connect?" — split assessment
- FPGA-side protocol: NO — decoded and edge-verified (M28 receiver FSM 80/80,
  arm bank + writes, window CDC M33/M34, readback path, CSN-gating M29-M31).
  A working firmware is now explainable step-by-step; m_capture replays it.
- Boot-load side: decoded on paper (header/CRC/frames, doc-07 diagnosis), but
  a custom image has NEVER been loaded on silicon (05-needs-david item 2 open).
  That's S1, with the flash DMM image + JTAG pins as recovery nets.
- Concrete de-bodge test proposed: Saleae-capture a working arm sequence,
  byte-compare against the M28 spec replay in sim.

### 2. Hardware needs
- The 2C53T itself: required (S0 verification + all bench gates S2-S5).
- Separate Gowin dev board: NOT a gate — toolchain is software-validated,
  Education can't validate PLL anyway (EX0312), recovery story makes
  scope-first testing acceptable. Dev board = optional insurance for S1b
  iteration and QFN48 pad probing.

### 3. Capacity reconciliation — RESOLVED (chipdb bel census)
288 logic tiles × (8 LUT + 6 DFF + 6 ALU) = **2304 LUT / 1728 FF / 1728 ALU**.
- Doc-07 capacities RIGHT, utilization WRONG (missed 493 DFFSE — M35 addendum).
- Doc-00/DS100E "2,304 FF" quote superseded for placeable resources.
- Corrected budgets: LUT 1039/2304 (~55% free); register-class 1416/1728
  (~18% free; 1372 FF + 44 latches share the DFF slot pool — Gowin DFF bels
  configure as FF or latch); ALU 192/1728 (~89% free). M35's "~21% FF" scare
  stands (its 1728 basis was correct after all).

### 4. New decision D6 — multi-bitstream mode library (David's idea)
Library of mode-specialized images (M0 DMM/fallback, M1 stock-compatible
scope, M2 scope+triggers, M3 high-rate specialty, M4 debug) selected by the
MCU and streamed on mode confirm. RECOMMENDED as end-state: the stock firmware
already proves the pattern (flash DMM image + SPI3-streamed scope image at
every boot). Build = one parameterized RTL core + per-mode configs (each image
= one config + one regression, not a new RE effort). Rules: runtime-tunable
params stay in one image (config registers); only structurally conflicting
feature sets (BSRAM/PLL allocation, clock plans) become separate images;
library in MCU flash (~115KB-class; FPGA user flash 96Kbit too small); CRC +
DONE-wait on stream; flash DMM image = universal fallback (degrade, never
brick). Open sub-questions fed to S0/S1: mid-session reconfig feasibility
(RECONFIG_N/mode pins), reconfig latency, MCU flash budget for the library.

### 5. Improvement menu (§9 of the plan)
Trigger bank / pre-post positioning / protocol-decode triggers / glitch capture
/ sample-rate uplift (biggest win, S0-gated) / channel math (MCU-side for
protocol compat) / trigger-out on spare output cells. Hard limits: BSRAM maxed
(D4 folding is the only lever), no DSP blocks, ~18% register headroom.

## 2026-12-09 (cont.) — M37: DMM-fix thread opened + OpenScope repo-integration question (decisions recorded; no files moved)

David recalled the stock DMM image is itself a bodge (returns 7-seg-style
digits + range for the MCU to decode; "weird range/format" corner cases) and
asked (a) whether fixing it is viable, (b) whether this RE work belongs in the
OpenScope-2C53T repo (analysis yes, FNIRSI-licensed bitstream no). Recon done;
decisions recorded in docs/09 (D5, D6-M0). NOTHING MOVED yet — fpga/ repo
stays the working repo per David.

### What already exists where
- OpenScope repo = /home/david/osc = github.com/DavidClawson/OpenScope-2C53T
  (public, 935 commits, main in sync with origin; clean-tree at recon time).
- reverse_engineering/FPGA_PROTOCOL_COMPLETE.md (1233 lines) ALREADY documents
  the MCU<->FPGA split from the MCU side: USART2 @9600 (commands + METER DATA)
  and SPI3 @60MHz (bulk ADC). DMM frame format is specified there: 0x5A 0xA5,
  12 bytes — BCD digits [2-6] (cross-byte nibble pairs), status flags [7]
  (AC/auto-range/overload/polarity), range info [10-11] BE16. Meter RX ->
  FreeRTOS queue 0x20002D7C.
- OpenScope DMM decoder work is active: PR #101 (megaohm tenth-value fix),
  188-frame stock-grounded decoder tests, scripts/validate_dmm_goal.py
  (webcam-evidence goal gates, DMM_MODE_COUNT=11), bench meter coldtraces in
  ~/bench-2026-11-28/.
- The DMM FPGA image itself: NOT found anywhere (no extracted bin/fs). It
  lives in the FPGA's 96Kbit user flash; scope image header has bit_security
  SET — flash readability unknown.
- NOTE: our M28-M34 receiver/arm/readout decode is the SPI3 side (scope
  capture); the DMM data path is USART2 — a channel we have NOT analyzed on
  the FPGA side at all.

### DMM fix — three layers (all viable, complementary)
1. Decoder-side (pure OpenScope, no FPGA): extend the frame corpus at range
   boundaries/OL/AC-DC transitions; Ghidra stock-MCU decoder = ground-truth
   spec. Cheapest; addresses the observed weirdness directly.
2. Extraction (S0 experiment added to D5): attempt JTAG/SPI flash read of the
   DMM image. If readable, it is a TINY design — our GW1N-2 chipdb/unpack
   stack decodes it cheaply and yields the exact format + compute chain.
3. Clean M0 rebuild (D6): replace the stock DMM image with a well-defined
   format BY FIAT (both sides editable: FPGA RTL + OpenScope MCU firmware).
   Kills the bodge permanently; ADC front-end already decoded (M33/M34);
   LUT math suffices at 9600-baud update rates (no DSP needed).

### Repo integration — recommendation (pending David's go)
- YES for analysis: OpenScope-2C53T is the device's public home and already
  hosts MCU-side RE; our FPGA-internal half (clock tree, receiver FSM, BSRAM
  architecture, window CDC, readout, PLL findings) is the missing complement —
  and directly useful to its meter/scope contributors.
- MOVE LIST (when ready): docs 00-09 scrubbed of stock-bitstream data
  fragments; tools/m*.py analysis scripts; docs/09 plan.
- DO NOT MOVE: work/stock/* (FNIRSI-derived .fs/.bin); large oracle .fs
  artifacts (ours, but regenerable — move only if wanted).
- apicula GW1N-2 patches keep their OWN upstream path (tools/patches/staged,
  docs/04, docs/08 — PRs to yrabbit/apicula), separate from OpenScope.
- LICENSING FLAG (surfaced, David's call): the public repo ALREADY tracks
  converted stock-bitstream derivatives — fpga_bitstream/scope_bitstream_
  2c53t_v120.fs + scope_R1_validator.fs are COMMITTED (the raw .bin is
  gitignored via *.bin, but the .fs carries the same content in ASCII form).
  Options if removal is wanted: new-commit deletion (history retains), BFG/
  filter-repo scrub, or accept/assess. Flagged, not acted on.

### Cross-repo tension noted for S0
OpenScope claims SPI3 moves "250 MS/s waveform data"; 60MHz SPI3 physics caps
~60MB/s, and our forensics found a 25MHz osc + UNCONFIGURED PLL + PLL-clocked
ADC-clock forwarder. Actual ADC/forwarded-clock rate = S0 measurement (also
gates D1). Recorded in D5.

## 2026-12-09 (evening) — M38: session wrap — next-session notes + OpenScope push

Session close-out (David's call: notes + document + push analysis; licensing
flag from M37 explicitly accepted — "if FNIRSI reaches out, we can take parts
down"; no scrub needed).

### Done tonight
1. **docs/10-next-session.md** — state of play + prioritized agenda:
   software-side (S1b nextpnr rPLL feasibility; USART2 FPGA-side DMM analysis;
   MUX2 tree decode; LB11 LW-tap decode; S2 RTL scaffolding) and David/bench
   side (S0 bundle: osc pin, ADC-clock measurement [highest value], DMM-image
   flash-read attempt, R13C20 OBUF probe, top-edge bus map, MCU-project
   answers, branch merge decision). Known-traps list carried forward.
2. **OpenScope-2C53T push**: branch `docs/fpga-bitstream-analysis`
   (commit 9a950c8, pushed to origin) — new dir
   `reverse_engineering/fpga-bitstream/`: README + docs {00,02,06,07,09} +
   tools (all m*.py analysis scripts, fuzz.py, bin2fs.py, gowin-env.sh,
   patches/ 0000-0012, roundtrip-example/, bsram_alias_map.json). 73 files,
   728K. Verified: no .fs/.bin/netlists/large artifacts inside. Main left
   untouched — merge is David's editorial call (repo flow is PR/merge;
   CONTRIBUTING marks FPGA content maintainer-only).
3. Progress log + plan are the canonical record; doc 10 is the internal
   working agenda (stays in this repo, not pushed).

### Session arc (M32→M38)
PLL-input attribution (zero-config finding, H-PLL-OSC) -> BSRAM control
surface (BSRAMSEL-20 closed, rate-crossing architecture) -> window gating +
readout cones -> plan document -> capacity resolved (chipdb census) -> D6 mode
library -> DMM-fix thread + repo integration -> push.

### M38 addendum (same evening): OpenScope main push + references
David decided the analysis should be visible to contributors: branch merged
to main (fast-forward 9a950c8) + follow-up commit cf76ecd, both pushed to
origin; branch deleted after merge. README now references
reverse_engineering/fpga-bitstream/ in Project Structure, Key Documents, and
the Reverse Engineering section; new Help-Wanted §3c carries the three S0
bench asks (ADC-clock measurement, DMM-image flash read, R13C20 OBUF
identity); docs/README.md + reverse_engineering/README.md index entries added.
Devlog entry written in repo style: "The PLL was never configured"
(docs/devlog/2026-12-09-...md) + index row — narrative covers the zero-config
PLL finding, receiver FSM, BSRAM map, ODDR falsification, headroom correction,
and the wrong turns (frozen-bit-counter retraction, wire2global naming trap,
force-artifact episode).

## 2026-12-10 — M39: S1b — can the open toolchain CONFIGURE an rPLL? Pack path built; two fixes; dead-end root-caused (→ answered by M40)

Goal (docs/10 agenda #1): gate decision D1(b) — explicit PLL config for the
custom bitstream via yosys → nextpnr → gowin_pack → gowin_unpack.

### 1. Running nextpnr cannot place an rPLL (yet)
`work/s1b_pll/pll_top.v` (minimal rPLL design, IDIV/FBDIV/ODIV as binary-string
params) through the validated chain fails at placement:
`ERROR: Unable to place cell 'pll', no BELs remaining to implement cell type 'rPLL'`.
Root cause: the runnable binary (`~/gw1n2-apicula/tools/oss-cad-suite/libexec/nextpnr-himbaechel`,
Jun 9 build, configured `HIMBAECHEL_GOWIN_DEVICES=GW1N-2`) embeds a chipdb
generated BEFORE our fse_pll GW1N-2 work — its gowin_arch_gen WIP guard
("PLL not yet in chipdb") emitted the PLL tile without a bel. The current
apicula msgpack DOES have RPLLA (ttyp 50 @ grid (0,0), portmap F4/F5/F6 =
exactly the nets stock consumes — consistent with M32/M33). Fix path known,
not yet executed: Ubuntu 26.04 archive still carries libboost1.83-dev
(the Jun build's soname vanished in the 1.83→1.90 system upgrade); install
or extract locally → regenerate chipdb-GW1N-2.bba/.bin from current apicula
(`make` targets exist; build dir cache intact) → relink. NOTE: upstream
apicula master's Makefile now lists GW1N-2.msgpack.xz as a target too.
Deferred: M40 shows placement is the SECOND half of the problem.

### 2. Hand-placed PNR JSON bypass — pack side works structurally
Since the GW1N-2 has exactly one rPLL tile, placement knowledge is trivial:
hand-crafted `pll_hand.json` (NEXTPNR_BEL=X0Y0/PLL, settings mirrored from the
validated roundtrip incl. the `packer.arch=himbaechel/gowin` gate) feeds
gowin_pack directly. yosys keeps the rPLL blackbox intact and serializes
selectors as binary strings — matching set_pll_attrs' `int(val, 2)` contract.

### 3. Two packer gaps fixed (tools/apicula, committed)
- `_permitted_freqs` had no GW1N-2 entry (KeyError). Added
  `(400, 450, 3.125, 900, 400)` = GW1N-1 limits as HYPOTHESIS-grade proxy
  (same-die rationale; confirm vs datasheet before frequency-critical use).
- `UnboundLocalError: in_bank_attrs` for zero-IO designs (initialization sat
  inside the second-IO-pass loop; the unused-pin pass reads it unconditionally).
  Hoisted init — behavior unchanged for IO-bearing designs. Latent bug exposed
  only by IO-less feasibility designs; keep in mind for synthetic tests.

### 4. Result: pack succeeds, ZERO attribute bits written — silently
Variant A (IDIV=0/FBDIV=15/ODIV=2) vs variant B (IDIV=1/FBDIV=7/ODIV=4):
tile (0,0) gains no bits beyond the 7 always-on fragments; A≡B differential
empty (tools/m39_pll_fuses.py). Mechanism: `set_pll_attrs` resolves attrs to
logicinfo indices fine (24 keys; though ODIV code-30 has NO entries in GW1N-2
logicinfo at all), but `get_shortval_fuses` matches against
`shortval[50]['PLL']` — which holds only **7 rows** (indices 257/258/1362-6,
the trim boilerplate M32 found). Education `GW1N-1P5C.fse` ttyp-50 shortval
table 35 ('PLL') literally contains 7 rows. **This explains EX0312 at data
level**: the Education bundle cannot express rPLL divider config on ttyp-50.
No exception, no warning — silent no-write (trap noted).

### 5. Transplant hypothesis — considered, measured, REJECTED
Could GW1N-1's rich 190-row PLL table be transplanted (same die family)?
Measured: logicinfo index spaces are per-device enumerations (1366/1367
mismatch between families); only 51/190 GW1N-1 entries are even expressible
in GW1N-2's schema; trim codes 104-108 are P5C-specific (absent from GW1N-1);
tile geometries differ (68×28 vs 68×24 pip extents). A "transplant" would be
synthesis-from-assumptions, not engineering. DO NOT RETRY naive cross-family
transplants. (The right table turned out to be in the SAME device file — M40.)

### Honest-log notes
- H-ODIV-SEM: apicula + gowin_pll.py model ODIV as VCO-multiplier
  (`fvco = odiv*fbdiv*fclkin/idiv`), which reads backwards vs the usual UG286
  understanding (output division). Unresolved; matters when picking dividers
  in S2. Bench frequency measurement will arbitrate.
- Artifacts: work/s1b_pll/{pll_top.v, pll_top_b.v, run_s1b.sh,
  run_pack_only.sh, pll_hand{,_b}.{json,fs}}, tools/m39_pll_fuses.py.
Repro: work/s1b_pll/run_pack_only.sh && tools/oss-cad-suite/py3bin/python3.11 tools/m39_pll_fuses.py

## 2026-12-10 — M40: THE CONFIG SURFACE WAS NEXT DOOR — stock rPLL carried a real configuration all along, on tile (1,0)/ttyp-88

M39's dead-end investigation (where does the rest of the PLL attr table live?)
enumerated EVERY shortval table across all Education .fse files. Result:
`GW1N-1P5C.fse` ttyp **88** carries a **1351-row PLL table** — same device
file, same header logicinfo space (1367 entries ≈ 1351+slack), native and
complete. And ttyp 88 is ON THE GRID at **(1,0)** — the tile directly BELOW
the PLL interface tile (0,0). It has **zero bels** (routing pips + attr fuse
array only), so the unpacker's bel-gated PLL decode (`for name, bel in
tiledata.bels.items(): if name.startswith("RPLL")`) never looked at it.
Blind spot since M4; every prior PLL analysis (M30/M32) examined (0,0) only.

### The stock tile (1,0) decoded
- 275 set bits = 172 routing (exact pip selections through the tile — it sits
  on clock routes) + **103 attribute bits**, FULLY covered by the ttyp-88 PLL
  table. Zero residuals.
- Structured field banks (row bands): rows 2-3 PSA/PSC/PSD_COARSE phase-scan,
  rows 4-7 DIVA/DIVB/DIVC/DIVD four divider stages, row 9 FLOCK, row 10 FBSEL,
  row 11 FDIV, row 12 FLDCOUNT/FLOPTOP, row 13 GMCMODE, rows 14-15 IDIV/ICPSEL/
  INSEL, row 16 LPR, rows 18-20 PSA-PSD_FINE + PDN/PWDEN/RSTEN/IRS/SRSTEN enables,
  duty trims. Encoding patterns are clean nested binary fields per family.
- Vendor-decoder verdict (parse_attrvals + pll_attrs_refine, vendored code,
  no local reinterpretation), refined surface:
  **INSEL="CLKIN0" · IDIV_SEL=0 (÷1) · FBDIV_SEL=1 (×2) · FBSEL="CLKFB3" ·
  PWDEN/RSTEN="ENABLE"**
- Raw 39-field decode additionally: DIVA=10 DIVB=8 DIVC=4 DIVD=4, CKA-D=3
  (+CKx_IN=44), ICPSEL=50 LPR=26 FLDCOUNT=16 (the pump trio apicula's
  calc_pll_pump also computes — independent corroboration the fields mean
  what they say), GMCMODE=15 (= apicula default), DUTY_TRIM_A/B=37/33,
  PS*_COARSE/FINE≈1, PSD_COARSE=3, DPAEN/PDN/FLOCK/FLTOP=3, PLOCK/IRSTEN/
  SRSTEN=2.
- **Round-trip proof**: reconstructing fuses from the decoded attr set
  reproduces EXACTLY the observed 103 non-routing bits — missing 0, extra 0
  (tools/m40_pll_tile10.py). Decode is complete and self-consistent.
- **Probe control**: all 18 gw_sh probe bitstreams have EMPTY tiles at (1,0).
  The Education flow never programmed this tile — consistent with EX0312 and
  the 7-row ttyp-50 table. FNIRSI's production flow wrote that config with
  something else (full-license IDE or bespoke bitstream authoring).

### What this corrects in the record
- M32 "stock rPLL carries ZERO design config": stands for tile (0,0) only
  (boilerplate trims verified identical across probes). The DESIGN config was
  on (1,0) — addendum posted at M32 in this log.
- H-PLL-OSC: "dedicated input" half now FUSE-PROVEN (INSEL=CLKIN0 selects the
  dedicated/non-fabric input); "power-on defaults" half FALSIFIED — dividers,
  feedback selection, output stages and the pump network are explicitly
  programmed. Hypothesis retires as: confirmed-mechanism, corrected-details.
- M32's "attr fuse locus = tile (0,0)" and "bits would be hand-written —
  unvalidated": superseded — the native vendor table for the real locus ships
  in the SAME Education .fse we already have.

### Open questions (tagged)
- H-FREQ-SEM [open]: exact frequency semantics unresolved. If CLKIN0 rides
  the 25 MHz osc: ×2 feedback gives 50 MHz VCO — below classical Gowin VCO
  ranges (≥~320-400), so either ratio encodings differ from the naive reading
  (FDIV value ≠ multiplier?), DIVA-D are the real output prescalers, or
  CLKIN0 is not the osc path. UG286-family docs or the bench Saleae probe
  (S0 item 2 — now with prediction targets on BOTH sides) settles it. Note
  M33's rate-crossing architecture (BSRAM writes at "PLL rate", reads at
  25 MHz osc) constrains plausible answers: write-side domains must run ≥
  read-side meaningfully.
- H-TTYP88-IDENTITY [strong, not absolute]: table named PLL, field families
  match rPLL attributes exactly, geographic adjacency, full bit coverage,
  perfect round-trip. Absolute confirmation = write a known config via the
  extended packer and observe silicon (S3+).
- Which physical output (F4/F5/F6/F7 spine taps) corresponds to DIVA/B/C/D
  is not yet pinned (M33 mapped consumers: F5→GB20 capture, F6→GB50 ODDR,
  F4→GB60 dcs).

### Implications for decisions
- **D1(b) is alive with a concrete mechanism**: extend gowin_pack's RPLL
  branch to consult shortval[88] (native 1351-row table, key-compatible with
  the shared logicinfo) instead of/in addition to shortval[50]; then both
  stock-replication mode (write exactly the decoded config) and computed-mode
  (our own dividers, validated ranges) become writable. Placement half needs
  the M39 §1 nextpnr rebuild OR continued hand-placed JSON (trivial for one
  fixed tile; sufficient for S2/S3 milestones).
- Stock-compat mode (D6/M1) gets simpler: replicate (0,0) trims + (1,0)
  config verbatim — both now fully known at bit level.
- New S2 prerequisite: pin H-FREQ-SEM before choosing custom divider values.
- Caution for ALL prior "tile-level" conclusions that assumed the left-column
  tiles were fully understood: (1,0)'s routing role (172 bits, clock paths)
  was silently part of M21/M24/M25 clock-tap analyses via its PIPS — those
  remain valid — but any analysis that treated it as inert routing-only was
  missing its attr half. Re-audit list: none found requiring redo (spine/dcs
  work keyed on other tiles' tables); logged here so future sessions know the
  tile is no longer "just routing".

Artifacts: tools/m40_pll_tile10.py (decode + round-trip + probe control).
Repro: tools/oss-cad-suite/py3bin/python3.11 tools/m40_pll_tile10.py

### M40 addendum: sibling-blind-spot sweep — clean
Generalized risk check: the bel-gated decode hid (1,0); are there others?
Scanned every zero-bel tile on the grid (the only class that can hide from
attribute decode) for non-pip bits against same-ttyp attr tables:
- (2,0)/ttyp71 (below the PLL config tile): 70 bits, ALL pip-explained —
  pure routing in stock, unknown_17 table unused.
- (0,9)/ttyp145 (HCLK table): 13 bits, ALL pip-explained — inert.
- Grid-wide: (1,0)/ttyp88 is the ONLY zero-bel tile with non-pip bits.
Conclusion: the blind spot was exactly one tile wide, and it is decoded.
Method note: pip coverage used exact-subset matching (conservative — overstates
non-pip residue rather than hiding it).

### M40 addendum 2: trim-boilerplate replication gap (M39 by-product, noted late)
The hand-packed variants write only six row-3 default-config fragments to tile
(0,0) — they do NOT reproduce the vendor's always-on trim bits ((11,5),(13,5),
(25,5) region; identical across all gw_sh probes per M32 §5). So apicula's
pack path lacks even the boilerplate layer the vendor flow writes unconditionally.
Open question H-TRIM-REQUIRED [open]: does the custom bitstream need those
regulator trims programmed for silicon health, or are they don't-care?
Resolution: bench observation during S3 bring-up (does the part run stable
without them?) + vendor docs if obtainable. Registered in doc 09 open items.




### M40 addendum 3 (2026-12-10): public correction pushed to OpenScope-2C53T main
David approved the errata framing ("lesson learned and part of this
progress"). Pushed cf76ecd..440d7be to origin/main:
- devlog part two "One tile down" (docs/devlog/2026-12-10-one-tile-down.md):
  full blind-spot story, decoded stock config, controls, lesson filed;
  correction banner added atop part one (text preserved unedited);
  index rows both sides.
- README: RE paragraph rewritten (no more "never configures its PLL");
  Help-Wanted §3c reworked — ADC-clock ask now frames H-FREQ-SEM arbitration;
  new ask #4: full-license IDE ground-truth diff (community-routable).
- fpga-bitstream/: docs 06/09 synced (M39/M40 + addenda), status section
  updated, tools m39/m40 added.
Private-repo artifacts stay private per existing practice (work/s1b_pll/,
oracle .fs files).

## 2026-12-10 — M41: ttyp-88 write path BUILT — stock PLL config repacked bit-exact; field-level control proven

Implements docs/10 agenda #1 (the D1(b) mechanism). Three pieces:

### 1. gowin_pack raw-inject path (tools/apicula/apycula/gowin_pack.py)
The place() RPLL branch now accepts RAW_<ATTR>=<decimal> cell params:
- names resolve via attrids.pll_attrids reverse (+ CODE<n> escape hatch);
  values via db.logicinfo['PLL'] forward (code,val)->idx lookup;
- unknown name/value RAISES (loud failures — the M39 silent-no-write trap
  is closed by design);
- GW1N-2: fuses target the native config surface — ttyp-88 tile located
  dynamically on the grid (asserted unique), shortval[88]['PLL'] table;
  the 7-row interface-tile stub receives nothing from this path;
- presence of any RAW_* param skips the modeled set_pll_attrs path entirely
  (raw wins; mixing unsupported — documented in-code);
- every raw write prints its bit count + target tile (anti-silence);
- non-GW1N-2 devices: raw attrs apply to the placed tile's own table
  (generic fallback); no legacy-path behavior change (Gate C proves it).

Why raw-inject instead of extending set_pll_attrs: the modeled subset lacks
the die's real field families (DIVA-D, CKx(_IN), PS*_COARSE/FINE, duty trims)
and even defaults INSEL=CLKIN1 where stock programs CLKIN0. High-level params
(IDIV_SEL-style) remain the S2/S3 interface once freq semantics (H-FREQ-SEM)
are pinned; raw-inject is the precise instrument for replication + experiments.

### 2. Stock-replication proof (tools/m41_stockrep_pack.py) — ALL GATES PASS
[1] decode stock tile (1,0) -> 39 fields (m40 methodology, name-resolvability asserted)
[2] craft hand-placed PNR JSON (rPLL @ X0Y0/PLL, RAW_* params = fields verbatim)
[3] gowin_pack -> "RPLL raw-inject: 39 attrs -> 103 fuse bits at tile (1,0) ttyp 88"
[4] GATE A: packed (1,0) bitmap == stock's 103 non-pip attr bits — missing 0, extra 0.
    Bit-exact stock PLL configuration reproduction with open tooling. ✔
[5] GATE B differential: FDIV 2->4 + DIVA 10->16 moves EXACTLY 3 bits —
    (4,2),(4,3) [DIVA band] + (11,5) [FDIV band]; no strays elsewhere in the
    tile. Field-level control confirmed; nested-encoding coupling behaved. ✔
[6] GATE C regression: (0,0) identical to pre-M41 baseline (6 fragment bits). ✔

### 3. Consequences
- D1(b) mechanism: DONE for the pack side. Remaining for full auto-flow:
  nextpnr rebuild (agenda #2 — placement half) OR continued hand-placed JSON
  (sufficient for S2/S3 pack-side work today).
- Stock-compat mode (D6/M1) PLL content is now writable verbatim: the 39-field
  payload lives in m41's decoder output ( pll_stockrep.json carries it).
- Custom computed configs: choose values per family band; Gate B shows single-
  field edits are surgically isolated. Frequency VALIDATION still gated by
  H-FREQ-SEM + bench (S0 item 2) — writable ≠ understood-arithmetically yet.
- Trim boilerplate at (0,0) intentionally NOT replicated (H-TRIM-REQUIRED
  pending bench; raw path could carry those 7 codes too when wanted).

Artifacts: work/s1b_pll/pll_stockrep{,_var}.{json,fs}, tools/m41_stockrep_pack.py.
Repro: tools/oss-cad-suite/py3bin/python3.11 tools/m41_stockrep_pack.py

## 2026-12-10 — M42: nextpnr REBUILT with PLL bel + FULL open-toolchain flow reproduces stock PLL config bit-exact; UG286 doc-backing for the field map

Completes S1b (agenda #2 from docs/10-rev) and delivers the crown-jewel demo.

### 1. Rebuild recipe executed (no sudo, ~15 min wall)
- Boost 1.83: apt-get download (libboost1.83-dev, -program-options/-iostreams/
  -thread/-atomic 1.83 .0 + -dev) → dpkg-deb -x into ~/gowin-rebuild/boost183.
  Gotcha: boost_thread-config pulls boost_atomic — its absence failed the first
  configure (CMakeLists.txt:217 find_package).
- apicula env: FindApycula wants APYCULA_INSTALL_PREFIX/bin/python; the June
  venv is gone. Replaced with a 3-line wrapper script exporting
  PYTHONPATH=/home/david/fpga/tools/apicula (patched tree wins over any
  site-packages copy) → chipdb regenerated from OUR msgpack (build log confirms
  the warning paths come from tools/apicula).
- CMakeCache surgically patched (python script, backup kept as
  CMakeCache.txt.pre-m42.bak): Boost_DIR/INCLUDE/three *_LIBRARY_RELEASE/
  five component _DIR entries repointed into the prefix; stale
  FIND_PACKAGE_MESSAGE_DETAILS_Boost/Apycula lines dropped for rediscovery.
  Old binary preserved as build/nextpnr-himbaechel.pre-m42.
- make -j12: BUILD EXIT 0. New chipdb-GW1N-2.bin contains rPLL/RPLLA/PLL_50.
- Runtime needs LD_LIBRARY_PATH=~/gowin-rebuild/boost183/usr/lib/x86_64-linux-gnu
  (sonames libboost_*.so.1.83.0 not on system anymore).

### 2. Full-flow demo — work/s1b_pll/run_stockrep_fullflow.sh — ALL GREEN
pll_top_stock.v (rPLL + IBUF + OBUF, dynamic-adjust pins left FLOATING) →
yosys (blackbox intact, declared params survive) → rebuilt nextpnr:
**"rPLL: 1/1 100%"** utilisation, analytic placer solves type rPLL, CLKIN/CLKOUT
nets routed on global resources, "Routing complete. 0 errors" → RAW_* payload
(39 decoded stock fields) injected into the PNR json → gowin_pack prints
**"RPLL raw-inject: 39 attrs -> 103 fuse bits at tile (1,0) ttyp 88"** →
verify: packed tile (1,0) == stock non-pip attr bits, missing 0 / extra 0.
**PASS — an ordinary Verilog design through the entirely open toolchain now
carries the stock's exact PLL configuration.**

### 3. Two new traps logged (method notes)
- **Tie-off conflict**: tying the rPLL's dynamic-adjust ports to constants
  (PSDA/DUTYDA/FDLY/FB*SEL/ODSEL = 0) made the router fail with
  "Found two arcs with same sink wire X0Y0/C4: $PACKER_GND vs $PACKER_VCC".
  Portmap says PSDA1→C4; evidence suggests the arch models a default rail arc
  onto some PLL input wires which collides with constant-driver arcs
  (root cause inside router1/arch constant modeling NOT fully verified — tagged).
  Workaround: leave unused dynamic-control ports UNCONNECTED (floating);
  RESET/RESET_P/CLKFB ties are fine. Fixed design routes clean.
- **yosys auto-loads share/yosys/gowin/cells_sim.v** (oss-cad-suite): it
  DECLARES the generic rPLL primitive (UG286 §5.1 single-output family:
  FCLKIN/IDIV_SEL/FBDIV_SEL/ODIV_SEL/PSDA_SEL/DUTYDA_SEL/CLKFB_SEL/bypass/
  DYN_SDIV/CLKOUTD*_SRC). Consequences: (a) parameter overrides must use
  declared names (RAW_* rejected at read_verilog — hence the PNR-json
  injection step); (b) local redefinition of rPLL errors (Re-definition);
  (c) for S2: the sim model's parameter set does NOT cover this die's
  four-channel macro fields — the RAW/injection carrier stays until S2 defines
  the proper RTL interface (own wrapper module + packer type alias, or an
  extended local sim-lib copy under a different name).

### 4. UG286 doc-backing for the M40 field map (agenda #3 partial)
UG286-1.9.1 §2.3.1 is titled for **GW1N-1P5 / GW1N-2 / GW1NR-2** (our die
family!) and documents a FOUR-CHANNEL PLL (Fig 2-3): IDIV(1-64) → FBDIV(1-64)
→ CP+LPF → VCO → channels A-D each with ODIV.x(1-128) + PS/DT/CLKEN stages →
CLKOUTA-D; ports ODSELA-D[6:0], ENCLKA-D, ICPSEL[4:0], LPFRES[2:0], RESET_I/S.
The §5.1 "rPLL" (single CLKOUT + SDIV + CLKOUTD/D3) device table EXCLUDES our
family. Mapping decoded-fields ↔ documented ports is 1:1-shaped:
DIVA-D↔ODIV.A-D, CKA-D↔ENCLKA-D, CKx_IN↔input-stage config, ICPSEL↔ICPSEL,
LPR↔LPFRES, PSA-D_COARSE/FINE↔phase-shift (PS/PSDIR/PSSEL/PSPULSE) machinery,
DUTY_TRIM↔DT. H-TTYP88-IDENTITY upgraded [strong] → [very strong] (vendor's
own guide for this die describes a macro whose port list mirrors the decode).
Frequency formulas (all UG286 versions agree): fCLKOUT=fCLKIN×FBDIV/IDIV;
fVCO=fCLKOUT×ODIV; fPFD=fCLKIN/IDIV. For the four-channel variant, per-channel
outputs divide from VCO (fCLKOUTx = fVCO/ODIV.x per PLLO-section note).
Naive stock calc IF CLKIN0=25 MHz osc & values are literal ratios:
PFD=25, fVCO=25×2=50 MHz (!), channels A-D = 50/10, 50/8, 50/4, 50/4 =
5 / 6.25 / 12.5 / 12.5 MHz. That VCO is implausibly low for any Gowin PLL
range ever published (min ~320-400) → at least one naive assumption is wrong:
candidates: (i) FDIV fuse value ≠ literal multiplier (encoding offset like
IDIV=SEL+1 patterns elsewhere); (ii) DIVx values encode differently (e.g.,
index into {2,4,8,...} ladder — note DIVB values step by 8, DIVC/D by 4);
(iii) CLKIN0 is not the 25 MHz osc path. Bench measurement (S0 item 2) now
discriminates between these with ONE probe — prediction sheet should be
prepared before probing (agenda #3 remainder).

### 5. Status board
- S1b: COMPLETE (placement ✔ routing ✔ pack-write ✔ bit-exact-vs-stock ✔).
- D1(b): mechanism proven end-to-end minus silicon. Hardware validation remains
  S3 (write stockrep config → measure ADC clock → LOCK/frequency checks).
- Agenda #3 (H-FREQ-SEM): doc half DONE (formulas + mapping); numeric
  resolution still needs bench or encoding-offset experiments.
- (0,0) tile in the demo carries 26 bits (GSR/VCC/GND dummies now bind there
  legitimately) — none are the trim trio; H-TRIM-REQUIRED stands.

Artifacts: work/s1b_pll/{run_s1b_m42.sh, run_stockrep_fullflow.sh,
pll_top_float.v, pll_top_stock.v, stock_fields.json, pll_pnr_stock.json,
pll_stockrep_full.fs, pll_m42b*}; ~/gowin-rebuild/{boost183, apicula-env};
build cache backup + old binary alongside in the nextpnr tree.
Repro: work/s1b_pll/run_stockrep_fullflow.sh

### M42 addendum 2: it's PLLO, not rPLL — and the stock config is fully numerically consistent (doc pass)
Web/doc pass (agenda #3 doc-half) resolved H-FREQ-SEM's structure:
1. **Primitive identity**: this die family's PLL is **PLLO** (UG286 §5.3
   device table explicitly lists GW1N-2/GW1N-1P5; §2.3.1 is the die-exclusive
   four-channel architecture section). The generic single-output "rPLL" (§5.1)
   EXCLUDES our family — earlier formula applications were from the wrong
   model. yosys cells_sim.v has no PLLO (S2 note: instantiate under the rPLL
   name for nextpnr placement; treat F4-F7 as channel taps; RAW path carries
   config; optionally alias id_PLLO→id_rPLL in a future nextpnr patch).
2. **Datasheet limits confirmed**: DS100 Table 3-21 GW1N-1P5/GW1N-2 column:
   PFD 3-400, VCO 400-800 MHz (C7/C6), CLKOUT 3.125-800. The naive
   "VCO=50MHz" contradiction is real under the WRONG formula set only.
3. **PLLO formula chain + literal attr values + FIN=25 MHz yields ONE fully
   datasheet-consistent solution**: fA=50, fVCO=50×DIVA(10)=**500 ∈ [400,800]**,
   fB=500/8=**62.5**, fC=fD=500/4=**125**, PFD=25 ✓. Every constraint met with
   zero fudge — strong evidence DIV/FD/IDIV fuse values are literal ratios.
   Channel↔pin-wire mapping (which of A-D feeds F4/F5/F6) remains open, so
   the ADC-clock prediction is the SET {50, 62.5, 125} MHz. Notable: 125+DDR
   would finally reconcile the old "250 MS/s" claim; 62.5 sits just above the
   ~60MHz SPI3 ceiling consistently.
4. Deliverable: **docs/11-bench-prediction-sheet.md** — measurement target,
   fact table with citations, discrimination table (each outcome → conclusion
   → follow-up branches incl. cascade-mode /FIN-encoding fallbacks), post-
   measurement checklist (H-FREQ-SEM closure, D1 finalization, doc-07 rate
   plan update). This is the S0-item-2 prep David asked the agenda for.

## 2026-12-10 (cont.) — M43: the USART2 hunt ends in architecture — the FPGA never sees it; the meter is an isolated SD750x SoC

Agenda #4 (USART2 FPGA-side / DMM analysis). The hunt started on the FPGA side
and ended with a cleaner answer than any trace could have given.

### 1. What was done on the FPGA side first
- Full IO census of the stock netlist: 75 IO primitives across 30 tiles
  (36 top-edge bus IBUFs R1C2-R1C19(+R1C20_B), left/right ADC IDDRC capture
  pairs, osc tile R5C1 trio, mystery OBUFs R13C20_A/R1C20_A/R5C1_B, bottom-row
  singles incl. one true bidirectional IOBUF at R19C5).
- Built tools/m43_io_cones.py (wire-graph cone tracer over the flat netlist).
  Method finding: raw-text cones BREAK AT TILE-MESH LOCALIZATION — pad signals
  fan into intra-tile alias wires (F6->C4/C5; Q6->N26/S26/E26/W26/X03) whose
  cross-tile continuation the netlist renames (the M33 wire2global trap again,
  this time truncating walks silently). Deep cones exist for R19C7/R1C20/
  R19C18 (real logic) but clock-tree propagation inflates counts; absence of
  evidence via this tool is WEAK evidence — noted so nobody over-trusts it.
- Before grinding through globalization tracing, asked the prior question:
  which ENDPOINT is USART2 electrically connected to at all?

### 2. The architecture answer (repo-local, trace-backed — three sources agree)
- Issue #37 (board inventory, pre-V1.4 unit): **π122U31 digital isolator —
  "isolated UART between DMM and MCU"** + EL3H7 optocoupler (control signalling)
  + VPT 858B-02A PhotoMOS (HV range isolation), with RX/TX/GND/3V3 breakout
  pads ON THE MCU SIDE of the barrier.
- docs/board_revisions.md (OpenScope repo): **"The multimeter is a separate,
  isolated chip"** — SDIC **SD7502** photographed on a V1.4 unit (@githubalf
  #62; LQFP-64, 8.000 MHz crystal pins 59/60); the sanded early board shares
  footprint/pinout/protocol (UART pins 35/36, buzzer pin 28 via EL3H7).
  Stock firmware drives ONLY the SD7501 base 12-function set (disassembly
  0x0804C46C: mode table = exactly the 12 captured command IDs; no SD7502-only
  feature branches). Wire-captured MCU->meter command format
  `AA 55 05 <code> ... <(0x05+code)&0xFF>` — NOTE: differs from
  FPGA_PROTOCOL_COMPLETE.md's reconstructed TX frame (`00 00 cmd_hi cmd_lo ...`);
  the capture-backed form wins until reconciled.
- Issue #88 (V1.4 system map, deOliveira-R) correction row 4: **PA2/PA3 =
  "meter SoC UART across the π122U31 isolator (traced in #37)"** — explicitly
  superseding the "FPGA command UART" label. Plus PC11 = **SoC power/enable**,
  PC3 = meter buzzer line.
- Independent corroboration from our own firmware readings: the "measured wake
  1380 ms" comment beside FPGA_METER_SOC_WAKE_TIMEOUT_MS (fpga.c:6684) is a
  plausible meter-SoC power-on time after PC11 — not fabric behavior; and the
  function name `wait_for_soc` names its own endpoint truthfully.

### 3. Verdict
**The scope bitstream contains no USART2 logic because the FPGA is not on that
bus.** PA2/PA3 terminate on the isolator toward the SD750x. Every "FPGA
responses on USART2" attribution in the older docs (ARCHITECTURE.md block
diagram + rows, FPGA_PROTOCOL_COMPLETE.md §1/§2 framing, HARDWARE_TESTS.md
conclusions) inherited the Ghidra-side assumption instead of wire/truth
provenance. Lesson filed: observed bytes on a pin do not identify the far-end
endpoint; and our own agenda carried the misattribution forward (doc 09's
"DMM image in FPGA flash" theory lost its motivating case — see below).

### 4. Ripple effects (registered, decisions pending David)
- **M37 re-examination**: "DMM image lives in the 96 Kbit FPGA user flash" is
  unmotivated — meter data is generated by the SD750x, not the FPGA. Whether a
  second FPGA image exists/serves anything else is now a pure-RE question
  (flash-read experiment demotes from DMM-critical to curiosity).
- **M0 "clean DMM rebuild" reframes**: OpenScope's meter path ALREADY talks to
  the meter chip directly; the remaining DMM work is SD750x protocol mastery +
  decoder corner cases (Metalaria's corpus line), not bitstream authoring.
  Cheaper than planned — good news.
- **Public errata candidates** (NOT yet actioned — David's call):
  ARCHITECTURE.md (diagram + 4 rows), FPGA_PROTOCOL_COMPLETE.md (§1 table,
  §2 title/framing, TX-format reconciliation vs the captured AA 55 form),
  our published fpga-bitstream docs where they repeat the DMM-in-flash theory,
  OpenScope firmware naming (fpga_set_meter_mode* — functional, misleading).
- **New open item**: the top-edge 36-IBUF bus (R1C2-R1C19 + R1C20_B) is NOT
  UART — role still unidentified (census recorded above; cone tracing needs
  globalized wire mapping first).
- **#128 clarification**: s00500's BASEPRI/IRQ-masking mechanism stands, just
  against the meter endpoint; my own same-day comment there promised an
  "FPGA-side USART2 analysis" — correction posted.

Artifacts: tools/m43_io_cones.py (census + cone tracer, caveat-documented);
IO census reproduced by its default run.
Repro: tools/oss-cad-suite/py3bin/python3.11 tools/m43_io_cones.py

### M43 addendum (2026-12-10 cont.): community package pushed to OpenScope-2C53T main (0c446ed)
David: "whatever you think will be most valuable to the community" → chose the
package that (a) makes bench contribution decisive and (b) stops the
misattribution costing time:
- devlog part three "The bus that wasn't ours" (toolchain completion + PLLO
  numeric closure as Act I; USART2 traced-negative as Act II); index row.
- docs/11-bench-prediction-sheet.md PUBLISHED (public tree
  reverse_engineering/fpga-bitstream/docs/) — ask #1 now carries computed
  candidate rates {50, 62.5, 125} MHz + discrimination table.
- Ask #2 REPLACED: old "flash-read the DMM image" premised on the refuted
  DMM-in-FPGA theory; new ask = tap the isolator's MCU-side RX/TX pads with a
  USB-serial adapter → meter-traffic corpus for the decoder line (#101).
- ERRATA BANNERS atop ARCHITECTURE.md + FPGA_PROTOCOL_COMPLETE.md (endpoint
  superseded → SD750x behind π122U31; TX-format discrepancy flagged: captured
  AA 55 form vs RAM-reconstructed 00 00 form; SPI3 sections unaffected;
  original text preserved per house culture).
- Synced published progress log (M0-M43) + annotated plan doc + tools m41/m43;
  fpga-bitstream README status rewritten for M39-M43; "1 rPLL" clarified as
  PLLO-family macro.
- Repo hygiene catch while linking: my three December devlog entries used
  depth-1 ../reverse_engineering paths (broken from docs/devlog/) — July/Aug
  entries use ../../ correctly; all fixed + crude link-checker pass added to
  the workflow mentally (grep+exists check ran clean).

## 2026-12-10 (cont.) — M44: globalized cone tracer built — pads finally traced through tile boundaries

Follow-through on M43's method finding (flat-netlist cones truncate at mesh
localization). Built tools/m44_global_cones.py on apycula.tracing's machinery
(intertile wire geometry NSEW+segments, uturn wrap, bel pass-through), with
four extensions/corrections:

1. **IOLOGIC D/DI -> Q\* pass-through bridge** — upstream tracing doesn't model
   IOLOGIC bels; without it every top-edge A-pad cone died at its own tile's
   D input (1 tile / 3 nodes). With it: 13-15 tiles / ~210 nodes per pad.
2. **Structural backward bridges** (Q[n]->F[n] for DFF, F[n]->I0-I3 for LUT,
   IOLOGIC/ODDR output->input): needed because CFU internals are semi-implicit
   — DFF portmaps carry NO data pin at all (DFF4@R12C7: {CE,CLK,LSR,Q} only);
   its data arrives structurally as LUT4's F4 (pip C6<-F4 confirms
   propagation). Backward cones now climb through combinational clusters
   instead of stopping at the first flop. Semantics note: superset-of-
   programmed (structural possibility), documented in-tool.
3. **Vendored-copy bug fix**: upstream get_input_path_dict's FF branch reads
   `dest_wire[-1]` — an unbound/stale loop variable (would crash or misfire
   on any design hitting that branch first-in-tile). Fixed in our copy
   (f'Q{curr_wire[-1]}'); candidate upstream contribution.
4. Endpoint labeler with an honest caveat: tile-local wire names collide
   across tiles, so bel-label counts are noisy hints (RAM16=375 on one cone
   is mostly name collision); TILE-MASS histograms are the robust signal.
   Per-cone tile budget (default 400) flags TRUNCATED cones (global-clock
   explosions) instead of melting.

Validation against known ground truth: SPI3 inputs land exactly where M28 put
them (see M45 pin mapping); ADC capture cones terminate at BSRAM labels (M33
architecture ✓); osc pad cone is local + dedicated-path (M25 dcs hardwire is
invisible to fabric pips, as expected ✓). Artifacts: tools/m44_global_cones.py,
work/m44_sweep_stock.txt (full 60-pad sweep).

## 2026-12-10 (cont.) — M45: pad census — the top-edge "bus" is mostly PHANTOM, and the mystery OBUF is a real pin with a located driver

tools/m45_pad_census.py merges every IO primitive (netlist) -> site
(rc2tbrl_0) -> package pin/function (chipdb pinout['GW1N-1P5C']['QFN48XF'],
the authoritative local table) -> m44 cone stats. Output: work/m45_census.txt.

### Headline: the 36-pair top-edge IBUF bus cannot exist physically
- The QFN48XF table lists exactly 40 IO positions (+8 power = 48 pins, budget
  exhausted). Top-edge (IOT) bonded positions: **10** — JTAG TDI/TDO/TCK/TMS
  (47/48/45/44), GCLKT/C_1 (43/42), bare IOT15A/B (41/40), DONE/READY
  (37/38). The netlist instantiates IBUF pairs across ~26 MORE top-row sites
  (IOT2-6, 8, 10-13, 16-19...) that have **no pins to bond to**.
- Their cones confirm it independently: every phantom pair shows the same
  identical local signature (A≡B per column, ~15 tiles, endpoints in
  IOLOGIC/control-pin collisions, nothing propagating far) = floating inputs
  with residual programmed mesh. The "top-edge bus map" open item CLOSES as
  mostly-unbonded-silicon; even the 10 bonded IOT positions show the same
  local-cone signature (JTAG/DONE/READY monitored via fabric? or template
  artifacts — open sub-question below).
- Mapping validated against two independent known facts before trusting it:
  R19C18 = IOB18A/B = pins 23/24 = SSPI_CS_N/SI ✓ (M28 receiver inputs, deep
  294-tile cones) and R19C5 = IOB5A/B = pins 16/17 = SCLK/SO ✓.

### Bonded-pad role table (what IS connected where)
- Bottom (IOB): SPI3 quad (23/24 inputs deep-coned; 16 SCLK small cone via
  dedicated path; 17 SO bidir) + **pin 19 (IOB7B, GCLKC_4): the one deep
  non-SPI bottom input — 202-tile cone into mid-grid logic. Board-side
  question: what drives pin 19? Candidate: MCU control/clock line.**
- Left (IOL): ADC CH capture lines on pins 4/5 (GCLKT/C_7), 7/8, 11/12 +
  **table-absent but demonstrably live**: IOL5A/B (oscillator + ADC-clock
  ODDR — CT1113 gap re-confirmed) and IOL15A/B (capture pair). 
- Right (IOR): ADC capture on pins 34/33 (GCLKT/C_2), 31 + table-absent
  IOR3A/B, IOR5A/B pairs. **The §3c mystery output R13C20_OBUF_A = IOR13A =
  PIN 32 — a real bonded position.** m44 backward cone: immediate driver
  DFF4 @ grid(11,6)=R12C7, data = co-located LUT4 output (F4), LUT4 inputs
  arrive via trunks (E252/F7/F5 family) from wider measurement-side logic
  (cone mass spread over ~73 tiles, RAM16/LUT/ALU-rich). Ask #3 upgrades from
  "some OBUF near the measurement engine" to "pin 32, driven by R12C7 DFF4 —
  observe THAT register; trigger-vs-status naming still needs the board trace
  or a bench probe."
- Osc tile second buffer (R5C1_OBUF_B): driven by IOLOGICA Q4 in-tile; its
  pad identity unmappable locally (IOL5 absent from table). Low priority.

### New facts with PLL/boot relevance
- **Pins 2/3 = LPLL_T_FB / LPLL_C_FB — dedicated PLL feedback positions ARE
  bonded** (contrary to M32-era "no dedicated PLL pins in package" phrasing —
  true for clock INPUTS, false for the FB pair). Zero fabric primitives at
  those sites → either internal feedback or board wires worth knowing about.
  Added to the H-PLL-OSC/H-FREQ-SEM question family: what, if anything, is on
  pins 2/3 on the PCB? (#37/#88 inventories are the place to look.)
- **DONE/READY bonded at 37/38**: config-handshake hardware exists on this
  package; relevant to boot-sequence work (OpenScope F07 "Startup on Boot") —
  stock instantiates fabric IBUFs there like everywhere else on the top edge
  (same phantom-signature cones), so likely template residue, not designed
  monitoring. Open sub-question: what do pins 40/41 (bare IOT15) and 42/43
  (GCLK_1) connect to board-side?

### Table-completeness discipline (method note)
Table-absent ≠ unbonded: IOL5, IOL15, IOR3*, IOR5* are absent yet carry live
signals (osc measured since M25; ADC data captured since M4). The QFN48XF
table is authoritative WHERE PRESENT (40-position budget proof above depends
only on listed positions + package size) and demonstrably incomplete
elsewhere. Phantom-bus conclusion rests on the budget arithmetic, not on
absence alone.

Artifacts: tools/m45_pad_census.py, work/m45_census.txt (full 75-row table).
Repro: tools/oss-cad-suite/py3bin/python3.11 tools/m45_pad_census.py

### M45 addendum (2026-12-10 night): community sync pushed (OpenScope main af55aed)
README §3c ask #3 upgraded (pin 32 / DFF4@R12C7 specifics) + new ask #5
(board-side mapping of pins 2/3, 19, 37/38, 40-43 — routed to whoever has
PCB photos/inventories); tools m44/m45 + docs 06/09 synced to the published
tree; fpga-bitstream README status carries the phantom-bus finding. Date-label
correction across internal log + published devlog: M43/M44/M45 all happened
2026-12-10 (machine clock); part-three devlog renamed accordingly. Link check
clean on all touched files.

## 2026-12-10 (night) — M46: S2 first light — stock receiver FSM reborn as clean RTL, 79/79 transitions exact

Stage S2 (docs/09) kicked off: the M28-decoded physical-layer receiver ported
to parameterized Verilog with a trace-replay acceptance test stricter than the
original verification.

Artifacts (new top-level dirs rtl/ + tb/ + scripts/):
- rtl/spi_receiver.v — faithful port: phase counter (Q1'=!Q1, Q0'=Q0^Q1),
  count==3 pulse Y, gate Z=NOR(q0,q1,q2,lw), SI capture (si&z), 6-stage shift
  (&z per stage), tap (sh5&z); q0/q1/q2 next-state from extracted LUT INITs
  55a8/6ccc/7788 under calibrated convention index=I0+2·I1+4·I2+8·I3
  (anchors: a0a0→A&C, cc00→B&D, 8888→A&B, 0001→NOR4); all-zero fixed-point
  preserved exactly (0 ∉ minterm sets — matches M28 §4). R16C9_Q5 modeled as
  constant 1 (VCC-tied D by design; trace row 0 confirms bit position 6).
  lw input exposed for the stock LB21 carrier (tie-0 = trace conditions;
  CSN-equivalence argument M29 applies). Every signal carries its stock-cell
  provenance in comments. SIM_PRELOAD generate-guard keeps synthesis paths
  GSR-reliant like the stock image.
- tb/tb_m28_replay.v + tools/m46_gen_vectors.py + scripts/run_s2_sim.sh —
  canonical trace projected losslessly to hex vectors (sentinel-terminated);
  TB deposits row-0 state hierarchically, replays one posedge per row using
  the verify() input convention (row i-1 inputs → row i state), demands EXACT
  14-bit state equality.
- **Acceptance: PASS 79/79 transitions exact (80 captured rows)** — stricter
  comparison than M28's conditional relation checks, same data. First-run pass
  after vector generation; no equation corrections needed.
- rtl/README.md — layout, acceptance, five recorded design decisions, next
  increments checklist.

Scope note: physical layer only. Command decoder / CSN framing / byte assembly
(next increment) will need the policy_spi roots (R16C9_Q0/Q1/Q2) activated —
their full behavior likely requires the real LW signal (M28 §4 open thread).

Repro: scripts/run_s2_sim.sh

## 2026-12-10 (night, cont.) — M47: S2 synthesis smoke GREEN (RTL→bitstream, both modules) + protocol layer born (T1-T6 PASS)

Two closings in one milestone: the clean RTL now flows all the way to a packed
bitstream on the open toolchain, and the first protocol-layer module exists
with its acceptance test green.

### 1. Synthesis smoke (`scripts/run_s2_syn.sh [receiver|protocol|all]`)

New harness generator `tools/m47_synth_harness.py`: scalar-port Verilog wrapper
+ IO constraint from ONLY legally-bonded QFN48XF positions (ascending pin
order; skips non-IO sites and anything failing the packer's own loc2bank).
Flow per module: yosys synth_gowin → rebuilt nextpnr → gowin_pack:

- **spi_receiver**: 81-cell netlist → routed → **597,906-byte .fs**. Placement
  spread across 30 tiles (no guiding constraints — locality vs stock cone is
  informational only). Cell census honest note: synth_gowin inserts
  passthrough-LUT artifacts on FF-to-FF nets (45 LUT-family cells vs the
  stock cone's 15 LUT4); optimization is later work.
- **spi_protocol**: 68-cell netlist → routed → **597,906-byte .fs** (distinct
  md5; identical size = frame-padding coincidence, verified not a stale file).
  **The load-bearing verification**: the async CSN-clear formulation lands on
  real silicon primitives — post-synthesis netlist shows all 12 counter/shifter
  FFs as `DFFC` with dedicated CLEAR pins, and net ≡ `u_dut.csn` drives them.
  No sync-mux fallback. Gowin packs the register initializers as FF INIT, so
  sim and silicon agree on power-on state.
- Architecture discovery: **synth_gowin maps counters onto GW1N-2 ALU carry
  chains** (SUM/CIN/COUT cells appear in the protocol netlist). Stock uses
  zero ALUs anywhere (M28 cones were pure LUT4+FF) — headroom we inherit but
  stock never took.
- Toolchain facts pinned down en route: nextpnr placement lives in
  `attributes.NEXTPNR_BEL` ("X{col}Y{row}/bel"); axis convention verified
  against chipdb dims (rows=19, cols=20 ⇒ X=col 0..19, Y=row 0..18); pnr json
  module key renames to 'top'.

### 2. Packer/chipdb defects found & fixed (ours + upstream-shaped)

- **gowin_pack dangling arg**: line ~3672 referenced `args.allow_pinless_io`
  with NO argparse definition anywhere → AttributeError masked the intended
  named exception on any IO tile absent from the package bank map. Fixed in
  our fork: explicit `--allow_pinless_io` opt-in flag, loud by default.
  Upstream-contribution candidate.
- **IOR1A/IOR1B table-vs-pin_bank mismatch**: the QFN48XF table lists them at
  pins 35/36, but loc2bank rejects both (no pin_bank entries). Curiosity with
  teeth: stock's M34 cone instantiates an IBUF at **IOR1B** (one of the two
  M14 gate pins). Either the table over-lists or stock's gate input floats on
  this package. Registered as an open board question (pins 35/36 join the
  ask#5 family in doc 09). Harness auto-skips both sites with a printed note.

### 3. Protocol layer: `rtl/spi_protocol.v` + `tb/tb_spi_protocol.v` — PASS T1-T6

CSN framing, MSB-first byte assembly, first-byte command latch, level-based
envelope (framed/bitcnt/frame_cmd) for sclk-domain consumers. Wire spec cited
in-module: [W1] stock harness conventions (m_capture spi_frame), [W2] MCU doc
§3-4 (mode 3, software NSS, CS-high flush bytes), [W3] five observed arm-writes
(01 08 / 02 03 / 06 00 / 07 00 / 08 AD; addr→val working interpretation).
Tests: arm-write replay byte-exact; CS-high dummy clocks produce total
silence; mid-byte abort drops the partial with full recovery; 3-byte exchange;
empty exchange silent; back-to-back exchanges clean.

Falsification log (this module, honestly recorded):
- **v1 synchronizer-chain design: FALSIFIED in sim.** A slave clocked only by
  SCLK cannot observe a CS gap while the bus idles (zero edges ⇒ zero
  observations); frame boundaries smeared across exchanges and swallowed whole
  frames. Redesigned around CSN-as-async-clear (structural discard) + sticky
  (valid,payload) publish pair; then all six tests pass.
- **t=0 initializer race: FALSIFIED-then-fixed.** Declaration initializers and
  the stimulus `initial` block race at time zero; driving csn before init lands
  corrupted exactly the first exchange (rest exact — the signature that found
  it). Fix: #1 settle before stimulus. TB documents both traps inline.

Scope limits held visible: RX-only (TX/response mux deferred), no semantic
decode yet (five-address table is documentation, not hardware), functional
not structural parity (stock alignment rides the unresolved LW layer — M28 §4).

Repro: scripts/run_s2_proto_sim.sh; scripts/run_s2_syn.sh all.

## 2026-12-10 (night, cont. 2) — M48: arm-writes now DO something in sim — exchange router + window model, pipeline T-P1..T-P8 PASS; one more idle-physics law discovered

Doc 09's S2 clause ("arm sequence reproduces M34 window behavior in sim")
advanced at the MECHANISM level, with every epistemic slot explicitly labeled.

### 0. Semantic recon first (what we refused to guess)

Before building: swept both repos for any decode of the five arm-write pairs
(01 08 / 02 03 / 06 00 / 07 00 / 08 AD). Result: **never semantically decoded
on either side.** Trap defused en route: FPGA_PROTOCOL_COMPLETE.md §5's big
command tables are the USART2/meter (SD750x) command space — M43 territory —
NOT the FPGA SPI3 space; conflating them would have fabricated semantics.
ACQUISITION_TASK_DEEP_DIVE.md gives runtime mode traffic (pre-acq
command_code = 0x80|(range&0x7F), per-mode readouts) but not the arm pairs.
Prior-gen tools m_arming.py/m_rearm.py exist (their docstrings pose exactly
the re-arm question) but their m5-era netlist input is gone; the re-arm
condition stays OPEN (bench note: toggling the candidate run pin alone did
NOT re-arm). Conclusion: build mechanism on verified facts; carry address
meaning as swappable parameters.

### 1. New modules (all three acceptance-tested)

- **rtl/spi_cmd_router.v** — exchange packetizer between spi_protocol and
  semantic consumers. Straddle-safe by construction: accumulates on rx_valid
  ALONE (the final byte of every exchange arrives via the straddle path since
  the bus parks after the last bit); wide (11-bit) length counter so 1KB
  dummy-clock readout exchanges cannot alias onto len==2; emits BOTH the raw
  exchange view (ground truth) and the len==2 write-pair HEURISTIC with its
  caveat documented in-module: phase-7 handshake shows (05,00) inside one CS
  block intended as two single-byte commands — length alone cannot determine
  semantics. [W1/W2/W3 citations in header]
- **rtl/window_model.v** — behavioral capture-window controller. Epistemic
  inventory in the header: [F] gate = run & ~done (stock R13C2_LUT4_3 INIT
  0x3300, M7/M8); [F] capacity 256 words/run + halt-at-capacity (one-buffer-
  then-halt pathology, M7/M34); [H] ARM_ADDR/ARM_VAL parameter slots (default
  01/08 — the working interpretation, nothing silent); [A1] re-arm = fresh
  matching pair (pending m_rearm evidence); [A2] single abstracted tick domain
  (stock has PLL+osc dual-domain CDC — integration must add a real stage);
  [A4] one-shot edge-detect of arm episodes (see §3).
- **tb/tb_pipeline.v** — end-to-end pads→protocol→router→window, T-P1..T-P8:
  inert writes leave the window untouched; arm-write opens it; 256 ticks →
  done, gate drops, count FREEZES at capacity across further ticks (pathology
  reproduced); re-arm restarts; handshake shapes take the cmd_single path
  without window effect; pair-shaped (05,00) fires the heuristic but addr
  mismatch keeps the window inert; 3-byte exchange commits raw-view-only;
  empty exchange fully silent. Runner: scripts/run_s2_pipeline_sim.sh.
  Regressions: receiver 79/79 and protocol T1-T6 still green.

### 2. Falsification/correction log (this milestone)

- **"One-cycle strobe" is a LIE on a parked bus**: pulses persist as levels
  when no SCLK edges follow (mode-3 idles HIGH between exchanges). First sim
  run: window fill counter pinned at 0 — the held-high arm strobe re-fired
  the arm branch EVERY wtick. Fix: edge-detect assertion episodes in the
  consumer ([A4]); observers switched from sclk-edge sampling to net-event
  sensing (the edge-sampling counters missed the final exchange's strobe
  until the NEXT exchange supplied an edge — same root cause, observer side).
  This is the M47 idle-physics family again, third appearance: design rule
  now firm — anything crossing an idle gap must tolerate level semantics or
  use async primitives.
- Verilog gotcha re-encountered: `"a" + "b"` is ASCII arithmetic, not
  concatenation (produced a 150-digit number as the "PASS" message).

### 3. What this does NOT claim

- No semantic decode: which register each address configures remains open
  (both RE sides agree it's unknown). The [H] slots make the unknown
  explicit and swappable — when the LW/CEB thread or a bench session decodes
  an address, it's a parameter edit + TB expectation, not a redesign.
- No CDC faithfulness ([A2]): stock's window state lives in two clock domains
  with a handshake; this model is one abstracted tick.
- Re-arm semantics modeled, not measured ([A1]).

Repro: scripts/run_s2_pipeline_sim.sh (+ run_s2_sim.sh, run_s2_proto_sim.sh).

## 2026-12-10 (night, cont. 3) — M49: S2 core integrates — s2_core_top synthesizes+packs end-to-end, ~5% die utilization

rtl/s2_core_top.v composes the functional stack (spi_protocol → spi_cmd_router
→ window_model) as ONE design; dual clock pins (sclk / wclk) exposed honestly
for the eventual real sources; cross-domain strobe path documented as
handshake-pending ([A2]/[A4] interplay). spi_receiver deliberately NOT inside:
no consumer until the LW merge question resolves — wiring it in would have
yosys strip it as dead logic, fake consumers would enshrine an unproven merge.

Flow: `scripts/run_s2_syn.sh s2core` → yosys 209 cells → nextpnr routed (46
tiles, no stock-cone overlap as expected without guiding constraints) →
gowin_pack .fs. Census: DFFC=11 (protocol async-clear state, M47 pattern
holds in composite), DFFRE=40 (window sync-reset mapping), ALU=48 (wide
counters again), ~99 LUT-family + 79 FF total vs 2304-LUT/1728-FF class die
≈ 5% — S3 (IDDRC front-end + BSRAM crossing) and S4 (readback mux) have
enormous fabric headroom.

Housekeeping: harness pin selection now sorts package positions NUMERICALLY
(string-sort gave lexicographic pin order — cosmetic but trust-worthy output
matters); three smoke .fs files verified distinct-by-md5 though identical in
size (597,906 B — frame-structure artifact at this scale, logged unproven).

Repro: scripts/run_s2_syn.sh s2core (or `all` for the full trio).

### M49 addendum (2026-12-10 night): community sync pushed (OpenScope main 7a99837)
M46-M49 published: rtl/ (faithful receiver + functional protocol/router/window
+ s2_core_top), tb/ standalone-runnable suite (+ behavioral trace projection
with provenance note; verified running from the public tree pre-commit),
docs 06/09 through M49, tools m46/m47, devlog part four "The ghost bus and
the new core" (index row added), fpga-bitstream README status carries the
RTL-era summary with faithful-vs-clean-room wording kept precise. Link check
clean. Internal fpga repo remains the working tree; osc main = publication.

## 2026-12-10 (night, cont. 4) — M50 kickoff: S3 capture-path inventory — the write-clock split is now fuse-level fact

First structural pass at the capture datapath (tools/m50_capture_inventory.py,
output archived work/m50_capture_inventory.txt). One-hop resolution only —
cross-tile routing deliberately NOT chased here (m44 territory), everything
labeled.

### 1. DDR input census — 15 pads, two buses, exact match to prior evidence

- LEFT edge (CH1 bus, 8 DDR inputs): IDDRC A+B on tiles R6C1, R11C1, R15C1,
  R17C1 — rows {6,11,15,17} exactly matching M45's bonded IOL sites.
- RIGHT edge (CH2 bus, 7 DDR inputs): R3C20(A,B), R5C20(A,B), R11C20(A,B),
  R13C20(**B only**) — rows {3,5,11,13} = M45's IOR sites. The missing B on
  R13C20 is explained by ownership: that tile also hosts the mystery OBUF
  (pin 32 / M44-M45). 8+7 = m_capture's exact playback counts, independently.
- EVERY IDDRC: CLK ← **GB20** spine (M33's capture-write clock, now instance-
  level proven across all 15), CLEAR = LSR←VCC tie idiom (the M7 cells_sim
  trap class — inactive in silicon, permanent-reset in naive sims).
- ODDRC R5C1_B: CLK ← GB50 (M33's ADC-forward channel ✓), D0/D1 from local
  lanes (M8's constant-data clock forwarder consistent).

### 2. BSRAM write-side (A-port) truth table — NEW fuse-level fact

| buffer | tile | CLKA | CEA source | WREA | flavor |
|---|---|---|---|---|---|
| BSRAM_0 | R10C2  | **GB20** | R12C2_N21 (remote vert trunk — command/window region) | VCC | scope CH1 |
| BSRAM_1 | R10C5  | **GB40** | R10C5_X05 (LOCAL horiz trunk — different flavor!) | VCC | MCU/command side |
| BSRAM_2 | R10C14 | **GB40** | R12C14_N21 (remote vert) | VCC | MCU/command side |
| BSRAM_3 | R10C17 | **GB20** | R11C17_N21 | VCC | scope CH2 |

- **The write-clock split (GB20 vs GB40) is now visible at the pin level**:
  scope channels write directly in the ADC-capture clock domain; buffers 1/2
  write in a different global domain — hard corroboration of M34's "BSRAM_1/2
  = MCU-interface side" hypothesis from the clock side (previously inferred
  from SCLK-domain flops nearby).
- WREA ≡ VCC on all four — M8's "no decimation gating" re-confirmed at fuse
  level; capture rate lives entirely in the clock, not the enable.
- RESET/BLKSEL ties = the familiar W21 idiom; B-side pins are macro-internal
  aliases ([unresolved-local] — bsram_alias_map.json territory; M34's gated
  SCLK-domain B-side notes live behind those aliases).

### 3. Address counters — statically invisible, as expected

No flop drives an ADA net within one hop: counters route across tiles (M7
found them only under sim — linear, stride-16 raw assembly). Next lever when
chased: m44-style localized tracing from the ADA pins backward, or reuse
m_capture's simulated visibility.

### S3 build plan crystallized (next session's queue)

1. rtl/adc_front.v — clean-RTL front end: DDR pair → 18-bit word assembly
   (M7 geometry: [17:9]/[8:0] lanes, bit0 semantics still open) + address
   counter (linear, capacity 256 words/run).
2. Golden-vector acceptance: m_capture's stimulus + its $writememh BSRAM dumps
   become the reference; our RTL replays the same .mem stimulus and
   byte-compares its memory image. Same-standard-stricter pattern as M46.
3. Window CDC FSM last (needs the semantic/LW thread or bench arbitration).

## 2026-12-10 (night, cont. 5) — M50b: golden vectors FOUND, resurrected, and proven reproducible across 4 months

### Record correction first

Earlier milestones recorded the m5-era sim environment ("their m5-era netlist
input is gone") as LOST. Wrong conclusion from a relative-path search: the
entire workspace survived at `/home/david/m5/` — scope_unpacked.v (Jun 13),
bsram_alias_map.json (536 entries), simarm/ AND simcap/ build trees including
the Aug-14 capture run artifacts. Restored compatibility via symlink
`tools/m5 -> /home/david/m5`; no code changes needed. Lesson filed: absence
under a relative path proves nothing (same law as M45's table-absent≠unbonded).

### Reproducibility gates (all green, same day)

1. **Stimulus determinism**: `m_capture.py wave ramp` regenerates
   adc_left/right.mem BYTE-IDENTICAL to the Aug-12 originals (md5 match).
2. **Sim replay**: today's toolchain (`tools/oss-cad-suite` iverilog/vvp +
   restored netlist) reruns `+force_arm +force_run` and all four bsram*.hex
   dumps come out BIT-IDENTICAL to the Aug-14 survivors (md5 match). The
   gate-level spec is stable across the toolchain-drift window.
3. Archive layout: `work/golden_v1/{survived_aug14,reproduced_2026-12}/`
   (+ logs); md5s in manifest.json.

### Structural facts from the reproduced CH1 capture

- BSRAM_0: exactly **256 nonzero words**, range [259..8179], raw stride 16,
  **15 gap transitions** (e.g. 499→771) — the counter is not a plain linear
  march; gaps are new structural signal (wrap-point candidates).
- Geometry re-scored independently: best ramp continuity **55.8%** at
  addr-asc order, lanes word[17:10]/word[8:1] — EXACTLY the M7 residual
  fingerprint (lane bit0 semantics still open; dropping bit0 maximizes score).
- Decode tool: `tools/m50_golden_decode.py` → canonical byte streams
  (golden_ch1_bsram0_stream_{a,b}.hex, 512 bytes each) with rule + residual
  documented inline; RTL TBs consume these instead of re-deriving the scramble.

### Halt-at-capacity: OPEN QUESTION CLOSED with direct evidence

The dump held exactly 256 slots although sim sampled ≫ capacity. Probe:
rerun with `+capns=400000` (double window) → bsram0.hex **bit-identical**
(archived probe_bsram0_capns400k.hex + probe_capns400k.log). Writes STOP at
256 words: the one-buffer-then-halt pathology is now gate-sim fact [F], not
just the window_model's behavioral assumption [F-model]. rtl side may assume
capacity-freeze semantics.

### NEW open items discovered en route

- **BSRAM_3 wrote NOTHING** in this configuration: `+force_run` forces only
  the CH1 CEA-gate flop pair (R13C4_Q2/R13C3_Q2). The CH2 right-edge bus
  plays stimulus into its pads but the write-enable cone (behind BSRAM_3 CEA
  ← R11C17_N21 remote trunk, M50 inventory) never gets a forced state — so
  no CH2 golden vector exists yet. Finding the CH2 run/done flop pair
  (m44-style backward trace from BSRAM_3 CEA) is the next localization task;
  until then S3 acceptance covers CH1 only, honestly labeled.
- Address-gap causes (the 15 transitions) undecoded — candidate: playback
  wrap interaction or slot-banking; does not block CH1 acceptance.

## 2026-12-10 (night, cont. 6) — M51: CH2 write-enable DECODED + sim-verified; first-ever CH2 capture (partial lanes); "empty buffer" was a loader lie

### The decode (tools/m51_ch2_cea_trace.py + m51b_cea_netlist_chase.py)

m50b left BSRAM_3 silent under the golden recipe. Two tracers aimed at its
CEA cone (chipdb backward walk m44-style, then the sharper netlist-space
assign/cell chase m51b):

    BSRAM_3.CEA = R13C4_Q2 & ~R6C17_Q0        ← SAME run flop as CH1!
    gate LUT  : R11C17_LUT4_1, INIT=0x0f00, inputs {VCC, VCC, Q0, chain}
    chain (I3): R11C17_D1 ← R13C17_N20 ← R13C13_E80 ← R13C5_E83 ← R13C4_E13
                = R13C4_Q2 — pure routing long-haul; E-prefix naming obscured it
    inhibit   : DFFPE R6C17_DFFE_0, CLK←R6C15_GB20 (capture-clock domain!),
                PRESET routed (X05), D via LUT4_0 INIT 0xff00 (passthrough-I3)

Under idx=I0+2·I1+4·I2+8·I3 with I0=I1=1: F = I3 & ~I2 exactly. Positive
control: the same chase reproduced the DOCUMENTED CH1 answer verbatim
(R13C2_LUT4_3 ← R13C3_Q2/R13C4_Q2 pair) before CH2 was trusted.

**Sim proof**: new `+force_ch2` hook (forces R6C17_Q0=0) in m_capture →
[immediate] RUN=1 → F1=1 → CE1=1, and 15k+ writable clock edges at the
instance port. Equation holds end-to-end. Semantics of R6C17_Q0 (done?
busy?) remain [H]; POLARITY proven (Q0=0 opens).

### First-ever CH2 capture — and why it looked empty for hours

bsram3.hex was "0 nonzero" while the model's own instrumented write branch
fired 15,000+ times. Root cause: `_load_hex` silently mapped x/z tokens to
None, and every written word carries FLOATING upper-lane bits — the buffer
was full of unparseable lines all along. Loader fixed to report floating
words explicitly (check() now prints `[+N words containing x/z — FLOATING
LANES]`).

Capture facts (work/golden_v1/ch2_partial_first_capture/, README included):
* **256 words written — capacity-halt pathology reproduces on CH2** [F].
* Addresses [548..8691], raw **stride 17** with 7 gap transitions (CH1:
  stride 16, 15 gaps — different address synthesis between channels; open).
* Dead lanes uniform across all 256 words: dirty nibbles = bits{17,16} +
  one-of{4..7} (exact bit identity needs a per-bit probe — %h display
  conflates; corrected mid-analysis after initially misreading nibble
  positions as bit positions). Upper lanes ride alias fixes into R10C18_*
  whose upstream steering fabric isn't fully enabled under our force
  recipe — suspicion: SPI-config flops beyond ARM_FLOP_QS gate the right-bus
  lane muxes. NOT golden yet: labeled ch2_PARTIAL.
- Bonus observation: `+force_arm` ALONE (failed multi-plusarg invocation,
  see traps) wrote 54 words to BSRAM_0 — the arm-flop set evidently feeds
  real enable-chain state even without force_run. Small but real.

### Trap inventory from this hunt (all paid, all logged)

1. **vvp plusargs**: `vvp sim "+a +b +c"` passes ONE token — only the first
   matches; m_capture's run() splits argv properly, manual invocations must
   too. Cost one confusing cycle (forces "silently" absent).
2. `-g2005`: no `join_none` (SV-only) — restructure to module-level initial.
3. Icarus has no `$isx`; and the classic `(a !== a)` self-compare is
   **always false** — blind to x AND z. Use reduction-XOR === 1'bx idiom.
4. Block-local `integer mt = 0;` initializer — the recorded Verilog-2005
   trap, hit personally, again.
5. `m_capture.py build` REGENERATES tb_cap.v/prims_cap.v — mid-session debug
   edits get clobbered; archive probes before rebuilding or work from the
   compiled .vvp.
6. M50's "resolved-direct:N" census metric counted `[unresolved-local]`
   nets as resolved (desc() != "-") — overcounts drivenness; the floating
   DIA pins were "resolved" by that metric. Tool-quality note for m52.

### Queue crystallized (m52)

Per-bit dead-lane ID on CH2 → chase R10C18_F0 / R10C20_W2x chains to their
steering LUTs+flop selects (m51b machinery, seeds known) → extend force set
→ clean CH2 dump → decode right-bus geometry (ramp (i>>1)&0x7F expectation)
→ promote ch2 to golden. Then adc_front.v accepts BOTH channels' vectors.

## 2026-12-10 (night, cont. 7) — M52: CH2 lane geometry SOLVED at 100%; the hex-display lie, told three times

Continuation of M51's first (partial-looking) CH2 capture. The "dead lanes"
story collapsed under three rounds of evidence; what survived is exact.

### Method ladder (each step falsified the previous)

1. **Static liveness sweep** (tools/m52_lane_liveness.py, both buffers,
   DIA4-17): chains terminate at real drivers or stub nets (R1C20_Q4/Q5
   corner stubs, R10C3_F0/R10C18_F0). Fixed m51b's OUTPINS table meanwhile
   (IDDRC missing → live chains misreported as stalls).
2. **Macro wire-sharing discovered**: the amap fix list forces some
   "floater" stubs FROM BSRAM read-data pins (e.g. `force dut.R10C3_F0 =
   dut.R10C2_BSRAMDO6F0`) — write-input wires and read-output wires SHARE
   macro-internal nets. In sim they carry rq (B-read register, starts 0,
   never read in our recipe) → defined constant 0. This explains bit17≡0 on
   CH1 AND CH2, and bit8≡0 on both, without any mystery.
3. **Bus-separation const stimuli** (run1 L=FF/R=00, run2 L=00/R=7F;
   archived work/m52_lane_truth/): per-bit drive membership. First pass
   said CH2 right-driven={0-3,9-15} — WRONG, see (4).
4. **Walking-one blocks + direct pin probes**: lanemon probes (now baked
   into the m_capture template) read DIA4/5/6 = **1** under right-bus
   stimulus. They were never dead: %h prints the WHOLE nibble 'Z' when any
   bit z, so floating bit 7 masked bits 4-6 in every dump AND poisoned my
   classifier twice (float-mask subtraction ate them from the const-run
   result). Lesson filed hard: **never infer per-bit status from hex text —
   probe instance pins.** Third nibble-granularity trap of the day.

### Truth tables (final)

| buffer | live bits | holes |
|---|---|---|
| CH1/BSRAM_0 | {0..7}∪{9..16} = 8 pads × 2 edges | 8 = DO-shared const-0; 17 = DO6-shared const-0 |
| CH2/BSRAM_3 | {0..6}∪{9..15} = 7 pads × 2 edges | 7,16 FLOATING (probed z); 8,17 DO-shared const-0 |

The 7-vs-8 pad physical asymmetry shows up exactly where expected: CH2's
slots for a nonexistent 8th pad float instead of carrying data. M7's
"[17:9]/[8:0]" hypothesis is SUPERSEDED — true lanes [16:9]/[7:0] (CH1),
[15:9]/[6:0] (CH2); the long-open "bit0 semantics" question DISSOLVES
(bit0 = plain pad data, lit by L=FF).

### CH2 golden vector: extracted and verified

`word[15:9]`, addr-asc order, strict +1 per slot: **100.0% match (256/256)
against the regenerated right-ramp** ((k>>1)&0x7F word-level), offset 56.
Written to `work/golden_v1/golden_ch2_bsram3_lane_hi7.hex`. Discrimination
note: an earlier 99.2% "dup-continuity" score was Goodharted by a
near-constant stream — only cross-correlation vs the REGENERATED expected
sequence counted. Walk mapping confirmed independently: pad q → bits {q,
q+9}.

Address gaps refined: 7 transitions at EXACTLY every 32nd written slot
(idx 31,63,…,223) with data continuity unbroken across them — deterministic
stride anomaly (bank/burst structure candidate), not wrap randomness.

### Open items (honest remainder)

- `word[6:0]` (bottom lane / other edge): head looks near-ramp-with-breaks,
  overall ~12.5% vs strict ramp — carries *something* structured but not the
  clean twin of [15:9]. Unresolved; CH2 acceptance currently references the
  top lane only.
- Per-bit float confirmation for bits 4-6 vs 7 done by probe; bits 8/17
  shared-wire semantics understood structurally but their DOWNSTREAM use
  (readback mux masking?) waits for S4.
- Sim netlist (Jun-13 unpack via tools/m5 symlink) ≠ static-analysis
  netlist (M22 flat canonical): clock-tap names differ (R3C20_GB20 vs
  R3C15_GB20 etc.). Sim behavior unaffected (local taps forced ✓) but the
  divergence deserves a reconciliation pass before anything structural is
  claimed port-to-port.

Tooling state: m_capture template now carries force_ch2 + lanemon probes
(permanent); m50_golden_decode grew tolerant parsing + mask/mode flags, but
its 8-bit-slice search space does NOT yet cover 7-bit lanes — the 100%
decode above was an inline analysis; folding CH2-lane extraction into the
tool is queued.

## 2026-12-10 (night, cont. 8) — M53a: CH1 walk mapping + parser-bug erratum + stride corrections

### Erratum 1 — throwaway-parser addressing bug (self-inflicted, contained)

M53 inline analyses initially enumerated RAW dump lines including the
`// 0x...` comment every 16th line, inflating addresses (~addr/16). Produced
phantom "CH2 stride 17 / range [548..8691]" figures in M52's log and in
today's manifest addendum BEFORE detection. Corrected values below; ALL
order-based conclusions survive untouched (CH2 100% decode, gap ordinals).
Archive integrity verified independent of the bug: survived_aug14 md5 ==
manifest == reproduced (9d255a7e). Lesson filed (again, humbly): the
loader-with-comment-stripping-before-enumerate idiom exists for a reason —
reuse tools/m_capture._load_hex instead of hand-rolling parsers.

### Corrected stride/range facts (fixed parser)

| buffer | range | stride histogram | gaps |
|---|---|---|---|
| CH1/BSRAM_0 | [259..8179] | 16 ×240 | 272 (=17×16) ×15 |
| CH2/BSRAM_3 | [515..8179] | **16** ×248 | 528 (=33×16) ×7, slot-ordinals 31,63,…,223 |

Both channels: raw stride 16, identical END address 8179, periodic larger
jumps — the counters share architecture (start offsets differ). M52's
"stride 17/561" numbers are hereby corrected (erratum culture: original
entry preserved above).

### CH1 walking-one map (work/golden_v1/walk_bsram0.hex)

Clean 31-32-word block runs, every run a pair (L,H) with **H = L+8** in
every observed case: (6,14),(7,15),(1,9),(3,11),(2,10),(4,12),(5,13), and
the lone **(0)** run with NO partner — pad 0's edge-B copy lands on **bit 8,
the DO-shared const-0 hole**. Fully consistent with M52's truth table:
live={0..7}∪{9..16}; bit 8 = lost pad-0-edge-B slot; bit 17 = DO6-shared.

Open [H]: **bit 16** — never lit by any one-hot pad walk, yet lit under
L=FF constant stimulus. Not a plain pad copy; candidate: combinational
combination of pads or a second-source tap. Needs walk-style probing with
multi-pad patterns or S4 readback context.

Open: CH1 ramp-lane reconstruction — heads show pair-jump structure
(+1,+7 alternating) defeating uniform-stride models (best +2/slot fit
25%). Resolving it needs sample↔slot correspondence from sim traces
(m_capture [trace] lidx/lcur + VCD), not more inference. CH1 golden stream
stays UNEXTRACTED; adc_front.v acceptance therefore leads with the CH2
100%-verified lane + structural CH1 checks.

## 2026-12-10 (night, cont. 9) — M53b: rtl/adc_front.v BORN — first clean RTL to reproduce a stock-derived golden vector end-to-end

The S3 front end now exists and passes its acceptance suite (tb/tb_adc_front.v,
scripts/run_adc_front_sim.sh):

    PASS: adc_front acceptance clean (16 checks) — T-A mapping,
          T-B golden cross-validation, T-C structure

Design (epistemic tags in-file): behavioral DDR sampler mirroring the
trace-verified IDDRC semantics (Q0=D@posedge, Q1=negedge-f republished) +
portable core (word assembly, clean linear counter, LEVEL run/inhibit per
M48/M51 laws; capacity-halt deliberately LEFT to window_model — stock's
split preserved). Layout rule unified from M52/M53a facts: edge-A pad p →
bit p; edge-B pad p → bit p+BASE_B (CH1=8, CH2=9), destinations hitting the
bit-8 hole or leaving the word are dropped (that's pad 0's lost edge-B copy
on CH1 — the model reproduces the walk's lone "(0)" run for free).

### Results by layer

- **T-A mapping conformance**: one-hot pads 0-7, exact single-word compares
  at mid-cycle: every pad hits {p, p+8} exactly (pad 1-7); pad 0 hits {0}
  only — the hole eats its partner, matching stock walk runs verbatim.
  Inhibit parks wvalid LOW and freezes the counter (level laws hold).
- **T-B golden cross-validation** — the headline: replication of m_capture's
  playback protocol (shared clock, sample-per-half-period at +2.5ns) through
  OUR RTL yields word[15:9] streams with **0 mismatches vs the regenerated
  strict ramp AND 0 mismatches vs the stock-gate-sim golden file** (rotation
  search; tolerance was 8). First time clean RTL reproduces a decoded-stock
  vector through the whole capture front end. Hole audit: bits {7,8,16,17}
  tied 0 across all 256 words ✓.
- **T-C CH1 structural**: capacity 256 ✓, holes {8,17} ✓, and a NEW data
  point: our lower-lane continuity is **+2/slot at 100%** (left ramp has no
  holds; a word consumes two samples → stride 2). The stock survivor dump's
  pair-jump heads (+1,+7 alternation) do NOT match this simple model — a
  concrete clue that stock CH1's slot↔sample correspondence involves
  something beyond naive replication (address-gap shuffling? write cadence?).
  Keeps the M53a "CH1 golden extraction" item honestly open, now with a
  sharper question attached: trace sample↔slot mapping in sim (VCD or
  extended [trace] probes) rather than infer.

TB bug filed (self-inflicted, fixed same night): first T-A draft OR-accumulated
words across a 6-cycle window and caught one stale pre-transition word per
phase (extra bit always p-1 — sampler lag). Exact-compare-after-settle is
both simpler and stricter. The usual Verilog-2005 traps were avoided this
time by rewrite-before-compile (no join_none/$isx/for(integer) casualties).

## 2026-12-10 (night, cont. 10) — M54: slot-level tracing — perfect image reconstruction, the aliasing law, and T-D born

### Instrument

`+trace_slots` baked into the m_capture template: every posedge during the
capture window logs (lidx, lcur, rcur, cea0, ada, dia-word, ALL 16 left-edge
IDDRC Q outputs). Anchor saga, briefly: first attempt keyed on `playing`
(started pre-force, wrong regime); second on the run-flop VALUES — which
misfired at t=76ns because the natural pre-force state already reads
(1,0); final anchor = explicit `force_done` flag set by the main sequence.
Two wrong anchors in one night is the honest cost of not having a done-signal
idiom in a bit-banged TB — now it does. 4000 edges archived
(work/m54/slot_trace.log).

### Reconstruction: PERFECT

Per-edge (ada→first-seen dia) replay rebuilds the memory image **byte-identical
to the dump: 256/256 words × 18 bits, zero mismatches**, equal to the Aug
survivor values (addr259=0e471 ✓). Two consequences, both load-bearing:
*stored == live DIA wire at store instants*(no hidden pipeline between pin
and mem), and the trace method is proven as a golden-vector generator for any
regime we can force.

### The aliasing law [F-M54] — three old mysteries die at once

Loader fires every half-period; logged edges advance **lidx by +2** → any
lcur bit with period 2 (the D0 lane, lcur[0]) is **CONSTANT at the posedge
sampling view**. Measured directly: dia bits 8/17 high 0.0% over 4000 edges;
run1 (L=FF) bit8/17={0}; current dump bit1 toggles exactly 50%. This single
fact explains: M7's 55.8% continuity ceiling (a stuck bit inside every lane
candidate), M53a's pair-jump heads (+1/+7 alternation = permuted-lane bytes
containing stuck/slow bits), and the walk's lone "(0)" runs (sig-mask hid
partners compoundingly). Corollary filed: **CH1 admits NO strict arithmetic
decode** (best base+step·j fit: 25%) — its lanes are internally PERMUTED
(b0←D1, b2←D3, b3←D2 observed; D0-family degenerate) plus stuck-bit content.
The golden reference for CH1 is therefore the reconstruction itself:
`work/golden_v1/golden_ch1_bsram0_temporal.hex` (temporal write order,
proven equal to the dumped image).

### Attribution table status

tools/m54_slot_latency.py now carries a **degeneracy guard**: constant-series
matches print `** DEGENERATE **` instead of false 100%s. Result: 14 bits
STRONG-attributed at 100% (lower group lag-0 Q0 taps, upper group same pads
lag-1 — the DDR-pair structure confirmed cell-by-cell); bits 1/8/10/17
(D0/r17B family) UNATTRIBUTABLE from this stimulus — resolving them needs a
parity-breaking stimulus (e.g. alternate-sample patterns); queued, cheap.
Bits 8/17 upgraded from inferred-shared-zero to **directly observed tied-low
throughout live capture** [F].

### T-D: physics prediction transferred to RTL and verified

adc_front acceptance grew a fourth layer from these findings: our clean-layout
CH1 replay must show (i) ≥1 sticky lower-byte bit (the D0 alias — same
physics, independent implementation) and (ii) the EXACT +2/slot law
((L+2)&0xFF across consecutive words, ≥99% — carries make this sharp). Both
held first try:

    PASS: adc_front acceptance clean (18 checks)

The law holding on OUR core also retro-validates the playback replication
(frequency-phase relationship identical to stock's, since cadence algebra is
the same). Suite: scripts/run_adc_front_sim.sh, now 4 layers T-A..T-D.

Queue unchanged in priority: synthesis smoke for adc_front (next run_s2_syn
extension), CH2 bottom-lane semantics, parity-breaking stimulus for the
degenerate four, then window-CDC composition. Bench bundle still king.

### M54 addendum (2026-12-15): community sync pushed (OpenScope main 03f94d3)
M50-M54 published: rtl/adc_front.v + tb/tb_adc_front.v, with the four small
golden streams shipped as tb/golden/ (observed gate-sim data only, provenance
table in tb/README; the TB runs standalone via -DGOLDEN_HEX). Re-verified from
the public tree before commit: all four TBs PASS (receiver 79/79, protocol
T1-T6, pipeline T-P1..T-P8, adc_front 18/18); negative control (10 corrupted
golden lines) fails T-B as expected. Tools m50/m50_golden_decode/m51/m51b/m52/
m54 + updated m_capture.py; docs 06/09 + rtl/README synced; fpga-bitstream
README status carries the S3 summary; devlog part five "The buffer was never
empty" (index row added). NOT published: work/ bulk dumps and generated
tb_cap.v/prims_cap.v (netlist-derived), and the Dec 12 stray scripts
(bsram_init_decode.py, r1_build_validator.py). Link check clean.

> From here on the log covers our own designs. The current one lives in
> [`fpga/`](../../../fpga/) with its testbench and build. Paths such as `work/m65_*`
> point into the private working repo the log was written in.

## 2026-12-15 — M55: S1 "hello world" image built (bench pending)

First image authored end-to-end for the real board, staged for silicon.
`hello/hello_top.v`: SSPI pins only (SCLK 16 / SO 17 / CS_N 23 / SI 24, apicula
QN48XF numbering = m45 census), FPGA drives SO only. CS low + 64 clocks →
`48454C4F` ("HELO") + frame counter (+1/frame); CS high → SO = ~SI. No clock
source / PLL / BSRAM.

### Findings en route
- **SSPI_AS_GPIO = one fuse bit** (frame 3, byte 148, bit 1; isolated by packing
  the same P&R with and without `--sspi_as_gpio`). **Stock has the same bit
  set** — fuse location confirmed and consistent with Exp L (stock's config
  port closes after configuration).
- **Stock's 722 frames = 466 fabric + 256 BSRAM-init frames** (all zero in
  stock). apicula appends the init region only when the design has BSRAM, so a
  RAM-less design packs to 466 (`3b80 01d2`). Not a bug — but never yet fed to
  this chip.
- **apicula's 0x10 flags word `…ae…` is a generic default** (`gen_hdr`,
  "flags?"); stock writes all zeros. 0x0A footer = 16-bit BE sum of every
  frame's 152 data bytes (reproduces stock's `0x2377`); apicula already
  computes it (the chipdb template's zeros are a placeholder). Side note: the
  June R1 validator carries a stale 0x0A (`2377`; its own sum is `ae77`).
- `stockshape.py` reproduces stock byte-identically (CRC-16/ARC model: frame 0
  covers the post-preamble header minus 0xD2; frame n covers 6×FF + data), then
  gives our design stock's shape: 722 frames, flags 00. Both packings unpack to
  identical netlists; every frame CRC passes.
- **Two design traps caught on the desk:** (1) a 32-bit counter clocked by CS
  failed hold timing over general routing (skew ate the data path) → moved to
  SCLK; (2) a slave shifting on the RISING edge races the firmware's
  `bb_xfer()`, which reads MISO a few ns after raising SCK → shifts on FALLING
  edges now; `tb_hello.v` samples late (+20 ns) and its rising-edge negative
  control fails.
- P&R needs `--vopt disable_gp_clock_routing`: our GW1N-2 global-clock routing
  cannot route a pad clock on dedicated wiring yet; slow SCLK on general routing
  is fine.
- **Recovery/procedure fact:** with SSPI_AS_GPIO set (stock and hello alike) a
  configured part's config port stays closed until power loss, so every bench
  load needs a true FPGA power cycle after the IAP flash.

Firmware: OpenScope branch `fpga-hello` (`make guest-hello` stock-shaped,
`make guest-hello-native`), verdict on overlay line 4. Bench checklist:
OpenScope `docs/fpga_hello_world_bench.md`.

### M55 bench result (2026-12-16): loads, but no flip-flop ever clocks
Unit #1, `guest-hello` (stock-shaped): `CFG:0003F460 D1`, the first
open-toolchain image accepted by the chip (control before the power cycle:
`CFG:00000000 D0`, as predicted). The combinational path works (CS high → SO =
~SI, by hand over the GPIO shell) and loopback is 4/4, but every frame reads
`0000000000000000`. **⚠ The bullet above, "slow SCLK on general routing is
fine", is WRONG on silicon. See M56.**

## 2026-12-16/17 — M56: the open toolchain's flops never clock; vendor-built S1 PASSES on silicon

Bench bisect on unit #1, read by hand over the GPIO shell (`fpga busrelease`
+ `gpio`). Sources in `hello/diag/`.

| image | built by | tests | result |
|---|---|---|---|
| diag | apicula | toggle flops clocked from SI and from SCLK (X-wire clocks) | SCLK reaches logic (CS-high map 4/4); 0/8 and 0/8 toggles |
| diag2 | apicula | DFFP/DFFC, async from SI, D loaded on SCLK | frozen at power-up values |
| diag3 | apicula | diag2 + GSRI tied 0 (stock's VSS onto X0Y0/C4) | frozen |
| diag4 | apicula + `transplant_pack.py` | diag2 + stock's tiles (0,0)(1,0)(0,19)(9,10) bit-for-bit | frozen |
| **vdiag2** | **Gowin EDA** | **diag2's exact Verilog** | **6/6 checks OK: preset, clear, clock edge** |
| **vhello** | **Gowin EDA** | **hello_top** | **`HI:OK S:48454C4F D:+1 LB:4/4`; frames `48454C4F0000000{7,8,…}`; 3/3 runs** |

**S1 IS REACHED ON SILICON**, with a vendor-built bitstream: our firmware's
loader configured our own design and it runs, flops included. Board, pins,
loader, stockshape packaging and the designs are all good. **The fault is in
what the open toolchain writes.**

### The vendor oracle loads on our part
Gowin EDA Education V1.9.11.03, `set_device GW1N-UV1P5QN48XFC7/I6`,
`set_option -use_sspi_as_gpio 1`, IDCODE `0x0120681B`. Headless recipe:
`source tools/gowin-env.sh`, then `env -u DISPLAY -u XDG_SESSION_TYPE -u
WAYLAND_DISPLAY QT_QPA_PLATFORM=offscreen LD_LIBRARY_PATH=… LD_PRELOAD=…
gw_sh run.tcl` (it aborts on GLX/Qt with DISPLAY set). 466 frames;
stockshape takes it to 722. Builds of record: `work/m56_vendor/` (diag2),
`work/m56_vendor_hello/` (hello). The vendor's pin report agrees with the
apicula QN48XF numbering (16/17/23/24).

### What differs
- **Clock path.** The vendor puts SCLK on the global network (`GB00`; it warns
  TA1132/PR1014 and drives the spine from general routing). Stock clocks flops
  only from GB/LB. **Ours clock via X wires (X01/X03) into CLK, a path no
  known-working bitstream uses.** Enabling global clock routing in nextpnr
  still fails ("Can't route the sclk_IBUF_I_O net … using dedicated routing").
- **Slice config matches.** For the same design the vendor's flop slice
  decodes to the same CLS attributes as ours (LSRONMUX=LSRMUX, SRMODE=ASYNC,
  REGSET as expected). Every set bit in all three bitstreams (vendor, ours,
  stock) maps to a known chipdb fuse, so there are no hidden vendor-only fuses
  on these tiles.
- **Not the cause (checked):** chip-wide config (diag4 transplant); GSR (diag3);
  CE. Stock's 266 working clocked slices set no CE bits either, so "no bits =
  CE high" is right. The vendor fills every unused slice with DFFSE
  (CLK←X03, LSR/CE←X07). Stock doesn't, so the fill is a newer-tool habit.
- **gowin_unpack decode bug:** CLS bit (22,3) alone decodes as LATCH, but it is
  also "REGMODE=FF & CLKMUX_CLK=INV", so falling-edge flops read back as
  latches (stock shows 0 DFFN and 44 "latches"). The packing was right.

### Retraction
diag2 was first reported as "async preset/clear ignored". **Unproven:** on
this family a flop's power-up value equals its async value (REGSET serves
both), so preset/clear are only observable after a clock edge has loaded the
opposite value. With the clock dead, diag2 never tested them. The proven fault
is the clock alone.

### Next
Teach nextpnr/apicula the GW1N-2 path from a general-routing (or pad) source
onto the global network, using the vendor build as the reference, then
re-bench apicula's diag2 (the same probe, `probe_diag2.py`). Secondary: find
out whether X→CLK is wrong in the chipdb or simply unusable.
Bench scaffolding (images, probe scripts, openscope target patch):
`~/projects/fpga-support/m56/`. Firmware targets: OpenScope `fpga-hello`.

## 2026-12-17 — M57/M58: S1 PASSES ON THE OPEN TOOLCHAIN (GSR tie + no carry chains)

Bench on unit #1, same loop as M56 (IAP flash, true power cycle, `fpga hello`
over the CLI shell). Firmware targets on OpenScope `fpga-hello`.

| image | toolchain change | result |
|---|---|---|
| diag2-gclkpin (B) | M57: BUFG, every clock hop bit-identical to vendor vdiag2 | `D1`, **still frozen** (qp 1/1/1, qn 0/0/0) |
| hello-gsr | M55 hello (X-wire clocks) + GSR tie | `S:48450000`, frames `4845000048450000`: **flops clock**, counters wrong |
| hello-gclk-gsr | M57 hello (global clock) + GSR tie | `S:08400840`, frames `0840…` repeating: counters wrong, `D:+0` |
| **hello-noalu-gsr** | **`synth_gowin -noalu`, global clock, GSR tie** | **`HI:OK S:48454C4F D:+1 LB:4/4`; frames `…07/08`, `…09/0A`, `…0B/0C`, 3/3 runs** |

**S1 is reached with yosys + nextpnr + apicula.** Two toolchain faults, plus
one real timing limit:

### 1. GSR input never tied high (the cause of every frozen result)
The GSR bel's GSRI (active low) is wire **C4 of tile (0,1)**. Stock and the
vendor both drive it from VCC with the same 8 bits: `S220 <- VCC`
[(16,38),(16,41),(18,37),(18,38)] and `C4 <- S220` [(20,42),(20,43),(21,46),
(23,43)]. apicula treats the empty mux as VCC and sets none. On silicon that
holds GSR asserted, so every flop sits at its init value. Candidate B, with a
vendor-identical clock path, still froze. A desk diff of B against vendor
vdiag2 outside the logic tiles found the tie.
**Correction to M56:** "Not the cause: GSR (diag3)" was wrong. diag3 drove
X0Y0/C4, which is the PLL's PSDA input, not GSRI, and drove it to 0. diag4's
transplant covered tiles (0,0)(1,0)(0,19)(9,10) but not (0,1). M56's "the
proven fault is the clock alone" is withdrawn: the clock path was not what
froze the flops.
Workaround: `hello/diag/gsrtie_pack.py` wraps gowin_pack and sets the 8 bits.
It refuses if either mux is already in use. `work/m57_gsr/build.sh` re-packs
the M55/M56/M57 P&R results with the tie. Each output is its predecessor plus
exactly those 8 bits, all 0→1, verified by diff, and the script reproduces
the benched files byte for byte.

### 2. ALU carry chains miscount
With the GSR tie, ALU builds clock but count wrong. In hello-gsr the 6-bit
`idx` goes 0..15 then 48..63, so bit 5 flips with bit 4 on the 15→16 carry,
and the 32-bit frame counter never advances. Moving to the global clock
changes the pattern (`0840`) but not the verdict. nextpnr reports **no** hold
violations on the gclk ALU build, so timing does not explain it. The
vendor's passing hello uses 38 ALUs, so carry chains work on this die and
**apicula's GW1N-2 ALU/carry encoding differs from the vendor's**. Both
counter chains cross tile boundaries (`idx` X5Y15→X6Y15, frames X1Y14→X6Y14),
so the inter-tile carry is the first suspect, not yet established.
Workaround: `synth_gowin -noalu`, which builds the counters from LUTs (0 ALU
cells). Build: `work/m58_noalu/build.sh`.

### 3. X-wire clocks really do fail hold timing
The `-noalu` build placed with `disable_gp_clock_routing` fails nextpnr's own
hold check (clock skew up to 2.0 ns, slack −0.87 ns), so that variant was
never benched. Keep pad clocks on the global network, via the M42-rebuilt
nextpnr (`work/m57_gclk/build.sh`).

### Untested
guest-diag2-gsr, guest-diag2-gclkpin-gsr, guest-diag2-gclk (A), and
guest-hello-gclk without the tie were built but not benched. They are moot
after the noalu pass.

### Next
1. Bit-diff the ALU tiles, vendor vhello against ours, to find the carry
   encoding fault, then fix it in apicula.
2. Make the GSR tie native in gowin_pack for GW1N-2 (emit `S220<-VCC`,
   `C4<-S220` whenever a GSR bel is present), then drop the wrapper.
3. Fold the global-clock nextpnr into the default build.

## 2026-12-17 — M59: S1 passes WITH carry chains; the "carry-chain bug" was two other bugs

Bench on unit #1, same loop. Firmware targets on OpenScope `fpga-hello`.

| image | change | result |
|---|---|---|
| hello-gclk-gsr (M57, for reference) | ALUs, global clock, GSR tie | `S:08400840`, counters wrong |
| hello-strictvcc-gsr | + strict-VCC chipdb (same placement) | **counter +1 every frame**, full `HELO`, but every frame rotated 24 bits (`00000348454C4F00`) |
| **hello-strictvcc-cls3-gsr** | + gowin_pack CLS3/CLS2 fix (3 bits in 1 tile) | **`HI:OK S:48454C4F D:+1 LB:4/4`, frames `…07/08`, `…09/0A`, `…0B/0C`, 3/3 runs** |

M58's "apicula's ALU encoding differs from the vendor's" is **withdrawn**. The ALU
cells were right; their inputs were not.

### 1. Zero-bit "VCC" pips don't give a 1
The vendor's counter cell is `F000` (apicula's hadder: P = D, the counter bit on D).
Ours is nextpnr's optimised ADDSUB, `C03C` (P = D ? B : !B, G = B). That is an
equally valid half adder, **provided C and D are held at 1**. nextpnr routes those
constants through VCC pips, and 26 of them in the M57 build have **no fuse bits**
in the chipdb: `X03/X04/X07/X08 <- VCC` and `S/N/E/W260`, `S/N/E/W270 <- VCC`.
apicula and nextpnr treat such a wire as 1. The vendor never uses them. It ties
constants through `N220/W220/S220/E220/N200… <- VCC`, which have real 4-bit
encodings. The same zero-bit set exists in GW1NZ-1's chipdb, so the assumption
is upstream-wide.
A cell-level model of both ALU builds (`work/m59_vcc/analysis/`) reproduces the
bench frames only if the zero-bit W260/E260 inputs read **0** and N260 reads 1
(once fault 2 below is modelled too). So these wires carry whatever the
routing defaults to, not a guaranteed 1.
Fix: `NEXTPNR_GOWIN_STRICT_VCC=1` in nextpnr's `gowin_arch_gen.py` drops
zero-bit VCC pips, except on CE/CLK/LSR/SEL where stock's 320 working flops prove
the default. The switch defaults off. The control chipdb (same generator, switch
off) reproduces the benched M57 image byte for byte. nextpnr is git-ignored here;
its working tree is saved as `tools/patches/nextpnr-gw1n2-working-tree.diff`
(base commit in the file).

### 2. CLS3 defaults overwrite CLS2's flop config (placement-dependent)
A LUT in LUT6/LUT7 makes gowin_pack create slice entry 3 with no attributes and
write CLS3's "no flops" defaults (`LSRONMUX=0`, `REGSET=RESET`). On GW1N-2, three
of those fuses, (20,35)(21,35)(22,36), are CLS2's LSR/REGSET bits. So CLS2's
preset flops silently became LSR-off RESET flops, and idx[3:4] never preset:
idx started at 39, hence the 24-bit rotation. Gowin EDA sets those bits only in
tiles where CLS2 has no preset flops (5 tiles in vhello, all such). Fix:
`tools/patches/0013-m59-cls3-cls2-fuse-overlap.patch`. When slice 2 holds flops,
CLS3 does not write bits that belong to CLS2's table. Repacking changes exactly
those 3 bits in X3Y13.
The M55/M57 ALU images had this too (X5Y15 / X3Y13), so their failures mixed
both faults. The controlled pair still separates them: VCC fix alone gives
correct counting with the rotation, and adding 0013 passes. apicula's unpacker
also misreads CLS2 there (it showed RESET/no-LSR where the packer had written
SET/LSRMUX), so check CLS2 attributes against raw bits.

### Where things stand
Open toolchain + three fixes (GSR tie wrapper, strict-VCC chipdb, 0013) builds
hello normally, ALUs included. `-noalu` is no longer needed. Build:
`work/m59_vcc/build.sh` (reproduces the passing image, SHA256SUMS).

### Next
1. Make the GSR tie native in gowin_pack and drop the wrapper.
2. Make strict VCC the default for GW1N-2 and fold it into the normal build.
3. Consider upstream reports: zero-bit VCC pips (also in GW1NZ-1) and the CLS3/CLS2 overlap.

## 2026-12-17 — M60: GSR tie made native (chipdb bel location)

Bench on unit #1: `guest-hello-m60-nativegsr` (OpenScope `fpga-hello`) reads
`HI:OK S:48454C4F D:+1 LB:4/4`, frames `…07/08`, `…09/0A`, `…0B/0C`, 3/3 runs.
It was packed by plain gowin_pack, with no `gsrtie_pack.py`.

M57's "apicula sets none of the GSR bits" was the symptom, not the cause.
`fse_create_gsr` gives every device not listed the generic location (0,0)/C4.
On GW1N-2 that wire is the PLL's PSDA input. GSRI is C4 of tile (0,1), where the
fse data also puts a GSR bel. nextpnr always adds a GSR cell tied to
`$PACKER_VCC` when the design has none (`pack.cc`). So every design got VCC
routed into the PLL and an undriven GSRI. Fix: `tools/patches/0014`, one branch
moving GW1N-2's bel to (0,1).

- Control: the chipdb rebuilt from unchanged sources decodes identical to the
  installed (Dec 9) one. With 0014 it differs only in `extra_func` (0,0)→(0,1).
- The hello P&R places identically except the GSR cell (X0Y0→X1Y0). The router
  ties C4 ← N222 from `N220 ← VCC` two rows down (real 4-bit pip), not the
  vendor's S220 path; the stray (0,0)/(0,2) bits are gone. Other nets routed
  differently, so this bench also re-validates strict VCC + 0013 on a second
  routing.
- The msgpack is git-ignored and `chipdb_builder` needs `msgspec`, which no
  local python has (a venv works). `work/m60_gsr/build.sh` refuses a stale
  msgpack and gives the rebuild command. The build is deterministic (3 runs).

`hello/diag/gsrtie_pack.py` is now obsolete, kept to reproduce M57–M59.
Next: strict VCC as the GW1N-2 default.

## 2026-12-17 — M61: strict VCC moved into apicula; the plain toolchain builds the passing image

No bench needed: the output is **byte-identical** to the benched M60 image
(`286d2c4b…`, HI:OK 3/3).

The zero-bit VCC pips come from apicula, not nextpnr. `fse_alonenode` lists each
mux's default sources. `create_vcc_pips` renames `Q6`/`Q7` in that list to `VCC`
(its comment: their fuses "look suspiciously similar" to VCC). Then
`create_default_pips` adds every listed source as a pip with no fuses. Result:
in all 288 GW1N-2 logic tiles (types 17/18/19), `X03/X04/X07/X08` and
`N/S/E/W 260/270` offer "VCC" for free, and M59 showed that reads 0 or 1
depending on the wire. `tools/patches/0015` adds `drop_default_vcc_pips`
(GW1N-2 only), which removes exactly those 36 pips (12 wires × 3 tile types),
keeping CE/CLK/LSR/SEL. The chipdb diff is only those 36 pips.

GW1NZ-1 rebuilt with the current builder has the same zero-bit pips in all 144
of its logic tiles. So the M59 note stands: it is not GW1N-2-specific in the
database. Whether it is harmless on that silicon is unknown, so 0015 does not
touch other devices.

- `work/m61_default/build.sh`: nextpnr WITHOUT `NEXTPNR_GOWIN_STRICT_VCC`;
  reproduces M60. The nextpnr switch is now redundant (left in, default off).
- nextpnr's installed `chipdb-GW1N-2.bin`/`.bba` regenerated from the patched
  apicula (Dec 10 copies kept outside the repo). A run with no `--chipdb`
  also reproduces M60.

**All three S1 fixes are now in tracked apicula sources (0013, 0014, 0015).**
yosys → nextpnr → gowin_pack, stock invocations, builds a working GW1N-2 image.
Reproducing M57–M60 exactly needs the msgpack/packer they were built with
(see each build script).

## 2026-12-17 — M62: S4 step 1 PASS — test pattern over the real readout protocol

New milestone ladder (agreed): (1) test pattern over the real protocol →
(2) CH1 live from the ADC → (3) dual-channel parity, defined by OpenScope's
own regression suite → (4) better than stock (no ~189 ms hold, hardware edge
select, adjustable trigger position) → (5) sample-rate uplift.

`rtl/tp_top.v`: SPI mode-3 slave on the SSPI pins speaking coldtrace's read
protocol (1027-byte windows: byte 0 `{0,frames}`, byte 1 `C3`, byte 2 opcode
echo, then 1024 samples; CH1 `i&FF`, CH2 `i>>2`; other opcodes "TP01").
SO launches on the RISING edge (full SCLK period for the next bit). DRDY on
pin 32 (IOR13A, stock's R13C20 OBUF) falls on the last bit of a full 0x04
window. `tb/tb_tp_top.v` plays the MCU side, with two negative controls (1-byte
sample offset → 5900 errors; no strobe → 4). Plain open toolchain (0013–0015,
installed chipdb, no wrappers), sclk Fmax 176 MHz vs a 60 MHz target. Build:
`work/m62_tp/build.sh`.

Bench, unit #1, OpenScope `guest-tp-coldtrace` (unmodified coldtrace + this
image):
- **10,240/10,240 samples exact** (5 frames × CH1+CH2, `openscope scope`),
  read at SPI3 `/2` = 60 MHz; 487 pairs in 88 s, 0 timeouts. Headers `xx C3
  04` / `xx C3 05`, frame counter advancing; status read `C3 03 54 50`.
- **PC0 edges == SPI3 OK (487/487): FPGA pin 32 is the MCU's PC0** data-ready
  input. That closes the R13C20 "role TBD" item (docs/09 §6).
- The display shows the pattern and the demo trace is gone. Rate ~5.5 pairs/s
  is the MCU waiting out stock's hold after each strobe, not the FPGA.

Next: step 2, CH1 from the ADC (adc_front.v + BSRAM capture + ADC clock).

## 2026-12-17 — M63: S4 step 2 in progress — readout on silicon, ADC not yet sampling the input

`rtl/cap1_top.v` (+ `tb/tb_cap1_top.v`, `work/m63_cap1/`): the M62 protocol
with real capture — 25 MHz osc on IOL5A, ADC clock out on IOL5B, left-edge bus
(IOL6A/B, 11A/B, 15A/B, 17A/B) → 1024-sample BSRAM record (CH1, opcode 04),
right-edge bus (IOR3A/B, 5A/B, 11A/B, 13B + IOR15A placeholder) → CH2 (05),
decimation by reg 0x01, fill/hold/DRDY handshake. Runtime knobs: `0D xx` ADC
clock source (0 osc/2, 1 osc/4, 2 held low, 3 held high); `0C xx` drives IOR1A
(bit1 enable, bit0 level); `0E` reads diagnostics (A5, seen-1/seen-0 masks per
bus, mode, last raw bytes, fill count, corner pads). Testbench PASS with
negative controls (crossed buses, decimation off by one, re-arm while full,
held-clock mode that still clocks).

Bench, unit #1, OpenScope `guest-cap1-coldtrace` (fpga-hello), JDS6600 1 kHz
1 Vpp sine into CH1. Image sequence and what each settled:

- **a: SPI counter never cleared.** Reads came back as the fill pattern
  shifted by 3 (+8k) bits, opcode never decoded, PC0 silent. The CS async clear
  had been routed onto a long-wire segment (index 0); M62 had landed on index
  1. apicula's GW1N-2 `_segment_data` is copied from GW1N-1 and marked
  UNVALIDATED (M13). **b: nextpnr `NEXTPNR_GOWIN_NO_SEGMENTS=1`** (new switch
  in `globals.cc`, recorded in `tools/patches/nextpnr-gw1n2-working-tree.diff`)
  plus a LUT1 on the clear: headers exact, PC0 edges == reads. Segments stay
  off until the map is validated.
- **c: ADC clock confirmed reaching the ADC.** Fabric-flop ADC clock (no
  ODDR). Clocked → bus toggles; held low/high → bus freezes (0x84 / 0x8B).
- **Left bus does not follow the input.** Bits 7..4 constant `1000`, bits
  3..0 noise (codes 0x84/0x89/0x8B). No response to DC steps −1..+2 V, to
  output on/off, or to 500/1000/2000 Hz (spectra flat). Same at 25 MHz (ODDR),
  12.5 and 6.25 MHz.
- **d: right bus static** (0xD8, later 0xC0 with keeper) in every mode.
  `--mspi_as_gpio` added: stock's config bits match it (IOR5A/B are MSPI).
- **Positive control** (stock bitstream, same firmware, same cable): CH1 shows
  the sine, 1.06 Vpp, raw 57..110. Analog path is fine.
- **e: I/O standard.** apicula defaults every bank to 1.8 V; stock's are
  LVCMOS33 + KEEPER (+ PCI clamp on inputs). CST now sets LVCMOS33/KEEPER on
  every port and DRIVE=16 on outputs (without it the output tiles decoded with
  no drive at all). No change at the ADC. NB: after a STOCK-bitstream boot the
  next image needs a real power cycle — stock closes the config port.
- **f: corner pads.** Stock drives IOR1A (pin 36) as an LVCMOS33/16 mA output
  and reads IOR1B and IOB7B (docs/09 had written R1C20 off as "dead"). Driving
  IOR1A 0 or 1 from here: pad follows (board pulls it low when undriven), ADC
  unchanged. IOB7B reads 1, IOR1B 0.

**Packer bug fixed (0016):** the M47 `--allow_pinless_io` path ended in
`return` inside `place()`'s cell loop, so every cell after the first pinless pad
was silently dropped (caught by decoding the bitstream before flashing; this was
the first build to use the flag). Pinless pads are now filed under the bank of
their nearest bonded neighbour and get the full attribute pass. M62 repacks
byte-identical.

**State:** the ADC converts and is clocked by us, but sits mid-scale and
ignores its input; the right bus does not move. The unreplicated stock feature
is the PLL (zero config fuses, power-on defaults, dedicated input from the osc
pin; ADC clock = CLKOUTD on GB50, IDDR = CLKOUTD3 on GB20). docs/09 S0 said to
measure that frequency before fixing a clock plan; step 2 skipped S0. Next:
an image that instantiates the PLL stock's way and counts its outputs against
the 25 MHz osc in-fabric, forwarding CLKOUTD to the ADC as stock does.

## 2026-12-17 — M64: stock's PLL measured on silicon (S0 done); the ADC still converts a constant with everything bitstream-visible matching stock

`rtl/cap2_top.v` (+ `tb/tb_cap2_top.v`, `tb/sim_rpll.v`): cap1 plus an rPLL
carrying stock's 39 decoded fields (M42 RAW_* injection), ripple /1024
frequency counters on every output + LOCK (diag 0x0E bytes 13..23), "0D xx"
widened (bits 2..0: 0-3 fabric clocks, 4-7 PLL outputs; bit 3 raw capture:
every osc cycle, CH2 record = phase tags), and `-DADC_ODDR` for stock's ODDR
forwarding. TB PASS incl. all cap1 checks; 3 negative controls fail as they
must (counter on the wrong output, raw mode off, mux ignoring mode 4).
Builds: `work/m64_cap2/` (fabric ADC clock), `work/m64e_oddr/` (ODDR + stock
CFG; reproduces the flashed cap2f byte-for-byte). OpenScope fpga-hello:
`guest-cap2-coldtrace`.

### Stock's clocks, measured (cap2c, unit #1) — docs/09 S0 is DONE

LOCK = 1, no loss; counts are exact multiples of the 25 MHz osc:

| output | wire / stock route | MHz |
|---|---|---|
| CLKOUT  | F4 / TRPLL0CLK0 (stock: P46A tap) | 50 |
| CLKOUTP | F7 / TRPLL0CLK3 (stock: unused)   | 125 |
| CLKOUTD | F6 / TRPLL0CLK2 -> SPINE21 -> GB50 -> IOL5B ODDR (stock's ADC clock) | **225** |
| CLKOUTD3| F5 / TRPLL0CLK1 -> SPINE18 -> GB20 (stock's IDDR capture clock) | **125** (x2 edges = 250 MS/s, the marketed rate) |

Caveat: the F-wire port names are still the M19 hypothesis; the routes are
fuse facts. 225 MHz is far above an AD9288's rating, so either the part is
something faster or the ODDR path does not forward 1:1. Unresolved.

**Corrected 2026-12-24:** the 225 was wrong. An oscilloscope at the converters reads
**125 MHz** under stock ([#183](https://github.com/DavidClawson/OpenScope-2C53T/issues/183)),
and our own design measured 125 MHz for CLKOUTD (2026-12-19). CLKOUTD3 is 62.5 MHz, not 125
(2026-12-18); stock records on both of its edges. See `fpga/README.md`.

### Four things the PLL needed (each found on silicon, each now in tools)

1. **Spine pairings** (nextpnr, `NEXTPNR_GOWIN_PLL_SPINES`): apicula offers
   every TRPLL0CLKx on every SPINE16-21 (inherited table); on silicon only
   stock's pairings carried a clock. First image: three outputs dead, one
   reading an impossible 60x osc on a mis-paired spine. The filter had to
   cover relaxed (non-clock) sinks too and match on PIP names (the source
   wire of the pip is the PLL's F node, not "TRPLL0CLKx").
2. **PLLREG boilerplate** (packer): attrs 106/107/108 = 3 in the interface
   tile, which every vendor image carries and the M41 raw path never wrote.
3. **Constant ties on the PLL's dynamic inputs** (packer,
   `GOWIN_PACK_STOCK_TIES=<stock.fs>`): stock ties all of them (B0/B1 to VCC,
   the rest to VSS); ours floated (M42's workaround). With 2+3 but floating
   inputs: no lock, every output 0. With the ties: locked, all four running.
   H-TRIM-REQUIRED / the M42 tie-off trap are therefore answered: floating is
   NOT acceptable on silicon.
4. (stock global CFG, below, did not matter to the PLL.)

### Other packer fixes (0017)

- **Input-only banks were packed at 1.2 V**: a bank's VCCIO came only from its
  outputs; banks 3/4 (pure ADC data inputs) fell back to LVCMOS12, so 6 of 8
  left-bus bits were read through 1.2 V receivers in every image to date.
  Inputs' explicit IO_TYPE now sets it.
- **Corner pads**: IOR1A/B (pinless, on two edges) were filed under the top
  bank by a distance tie and moved its VCCIO; now their own pin_bank entry wins.
- CLAMP=PCI on inputs (stock's). After these, all six banks and every ADC
  pad decode identical to stock.

### The negative, now very tightly bounded

With the 1 kHz / 1 Vpp (and 5 Vpp / 100 Hz) sine on CH1, the left bus reads
0x8B +- a few LSB, bits 7..4 = 1000 constant, no tone in any bit's spectrum,
on every image:
- cap1g: banks/pads = stock. cap2c: PLL running, ADC clocked from each PLL
  output via fabric. cap2e: ADC clock chain = stock's link for link
  (TRPLL0CLK2 -> SPINE21 -> GB50 -> CLK1 -> IOLOGICB MODDRX1, attrs = stock).
  cap2f: + all of stock's global CFG (DONE/READY/I2C as GPIO, JTAG_EN, code
  11, POR=9) — pin-role bits no pad comparison can see.
- **The ADC drives the bus** (cap2d: left pulled UP, right pulled DOWN: bits
  6..4 stay 0, right bit 6 stays 1). Only IOR15A (placeholder) floated.
- **MCU state is identical** (full GPIO/AFIO/DAC/TMR13/TMR3/SPI3/USART2/CRM
  dump under stock's bitstream vs cap2d, same firmware build): only live
  inputs and a free-running counter differ. The bitstream alone decides it.
- IOR1A 0/1 makes no difference under either clock.
- Earlier "DC step" tests were INVALID: PC12 LOW = AC coupled (~9 Hz).
- Right bus reacts to the ADC clock (C0 with fabric clocks, A0 with the
  ODDR) but never to the input either.

What still differs from stock: logic + routing (BSRAM, IDDR capture instead
of plain inputs, stock's CLKOUTP/CLKOUT taps), the tile (0,0) PLL inputs
stock drives from F1/F3/F5/F7 (not copied: non-constant), and any part of
stock's design whose effect leaves the chip through a pin we do not know is
an output. Next candidates: replicate stock's (0,0) A*/B* PLL-input routing
(may change the frequencies), IDDR capture on GB20 like stock, and a
stock-bitstream negative control (stock with its ADC clock ODDR removed).

## 2026-12-17 — M64h: CH1 LIVE FROM THE ADC (S4 step 2 reached). IOR1A is CH1's converter clock.

**Result (unit #1, `guest-cap2h-coldtrace`, JDS6600 sine into CH1):** the
right-bus record (our readout calls it "CH2") tracks the generator —
0.5 Vpp/2 kHz → 29 counts, 1.0 Vpp/1 kHz → 54 counts (stock: 53 for the same
signal), 2.0 Vpp/500 Hz → 123 counts; frequency follows at a constant 2.000×
the true value (the decimated rate is half what the host assumes — a labelling
fix, not a capture fault).

**The cause of the whole M63/M64 "ADC ignores the input" chase:**
1. **IOR1A is a clock, not a control pin.** Stock puts an IOLOGIC **ODDR**
   (`MODDRX1`, CLK0 <- GB50 = CLKOUTD, D0 <- VSS, D1 <- VCC) on R1C20_A: the
   converter clock in ANTIPHASE to the IOL5B ODDR (D0 = 1, D1 = 0, verified
   on stock's (4,0) ties). The M63 pad audit called its fabric input
   "undriven" — true, the IOLOGIC drives the pad — and we only ever held it
   static (0C 02/03). With no encode clock, that converter's outputs sat at a
   constant. IOR1B is likewise an IDDR data input (on GB20), not a "gate".
2. **apicula has no IOLOGIC bel at (0,19)** (only BANK1/IOBA/IOBB; the
   shortval IOLOGICA/B tables exist and stock sets them), so nextpnr could
   never place that ODDR. M64h forwards `~adc_mux` through the fabric instead
   (`0C` bit 2; `-DIOR1A_CLK_DEFAULT` turns it on from boot), 12.5 MHz.
3. **The bus-to-channel mapping was backwards.** The physical CH1 input is
   the RIGHT bus (adc2_d), clocked by IOR1A. The LEFT bus (adc_d, IOL5B
   clock) is the other channel — it read a constant because NOTHING WAS
   CONNECTED TO IT, which every M63/M64 test then mis-read as "the ADC
   ignores the input". Its pull test (driven, constant) is exactly what an
   idle, correctly clocked converter looks like. To confirm: put the
   generator on the CH2 input and expect it on the left bus.

**Retractions:** M64's "the ADC still converts a constant with everything
bitstream-visible matching stock" — wrong channel; and the claim that the
PLL ties / CFG / bank work were needed for capture is unproven (M64h uses the
fabric clock, not the PLL). The packer fixes stand as fidelity fixes. The PLL
frequency counters are unreliable (CLKOUTD reads ~1 GHz since the ODDR
builds); the "225 MHz" is withdrawn pending a better measurement.

**Lesson (same family as the project's earlier ones):** a stable constant on
a bus was read as "input ignored" for two milestones because the test never
had a positive control on the SAME bus — the one channel with a signal was
the one whose clock we never drove. The cheap test that would have caught it
on day one: the generator on each input in turn.

Next: CH2 confirm on the left bus; proper IOR1A ODDR (add the IOLOGIC bels at
(0,19) to the chipdb, or inject at pack time) and the PLL clock; fix the
channel labels in the readout; then dual-channel parity (ladder step 3).

### M64h addendum — both channels confirmed (same image, no reflash)

JDS CH1 = 1 kHz / 1 Vpp into scope CH1, JDS CH2 = 300 Hz / 2 Vpp into scope
CH2. Left bus (readout "CH1") = 105-count span at 600 Hz reported → the
300 Hz / 2 Vpp signal = **physical CH2**; right bus (readout "CH2") = 53-count
span at 2000 Hz → the 1 kHz / 1 Vpp = **physical CH1**. Amplitude ratio 2:1
as driven, both frequencies at the same 2.000× label factor, every bit of
both buses toggling (diag seen masks FF/FF/FF/7F). The left bus therefore
worked throughout M63-M64; it simply had no signal. Dual-channel capture
works; fixes needed are the channel order and the rate label (ladder step 3).

## 2026-12-17 — M64i: both channels in order at true rates (unit #1)

`rtl/cap2_top.v`: CH1's record now comes from the right bus (IOR1A-clocked)
and CH2's from the left; the decimator is scaled to the real sample stream
(one sample per ADC clock = 12.5 MS/s, or 6.25 at osc/4), so record rates
match the timebase labels. TB: right bus carries the counter, step 100 at
0x0D (125 kS/s); one extra handover in the raw test (fills are 2x faster now).
Negative controls: undo the swap → 3 FAILs; undo the scaling → every step
misses. Build `work/m64i_order/`.

Bench (`guest-cap2-coldtrace`, M64i; JDS CH1 1 kHz/1 Vpp, CH2 300 Hz/2 Vpp):

| timebase | CH1 | CH2 |
|---|---|---|
| 0x10, 12.5 kS/s | 1000 Hz, 1.08 Vpp | 300 Hz, 2.07 Vpp |
| 0x0F, 25 kS/s | 999.9 Hz, 1.06 Vpp | 300.2 Hz, 2.05 Vpp |
| 0x0E, 50 kS/s | 1000 Hz, 1.04 Vpp | 300 Hz, 2.07 Vpp |

(Vpp through the host's existing per-range gain table, unchanged.) Both
channels live, in order, at true frequencies, from our own bitstream — the
substance of ladder step 2 for both channels. Step 3 = OpenScope's own
regression suite against this image (trigger, timebase, vertical cal).

## 2026-12-17 — M65 (in progress): hardware trigger; CH1's bit 7 was stuck in every image to date

`rtl/cap3_top.v` + `tb/tb_cap3_top.v`: M64i plus a trigger in stock's record
format (ring buffer, 512 fresh samples, CH1 crossing either edge, 512 more,
hold; PC0 strobe per 04/05 read; refill after the 05, acknowledged across the
clock domains). Firmware target `guest-cap3-coldtrace` (OpenScope fpga-hello).

**CORRECTION to M64h/M64i: CH1 was captured with bit 7 stuck at 1.** The M64h
addendum says "every bit of both buses toggling (diag seen masks
FF/FF/FF/7F)". The 7F says the opposite: the right bus's bit 7 was never seen
0. `adc2_d[7]` sits on IOR15A, the M63d placeholder; the real pad is **IOR1B**
(stock's IDDR input, R1C20_B). Proof, DAC1 sweep on unit #1, generator off:
{IOR1B, low 7 bits} runs 0, 53, 105, 142, 168, 193, 221, 255 for DAC1 1200,
1800, 2200, 2500, 2700, 2900, 3100, 3400, while the recorded byte never drops
below 128. The M64h/i amplitudes and frequencies stand (those signals stayed
above mid-scale, raw 187..240); any CH1 signal crossing mid-scale was folded.
Fixed in M65c (`adc2 = {ior1b, adc2_d[6:0]}`); the TB now ties pad 7 high, and
the old wiring fails 25 checks.

**Trigger level (M65b):** the comparator is the RAW ADC byte against reg 0x08.
EXP-56's "-28" is the firmware's own record offset (FPGA_ADC_OFFSET), so M65
subtracted it twice. With a level that compensated, M65 strobed on silicon:
62 PC0 edges over 31 pairs.

**OPEN, toolchain: the carry-chain build of M65 is broken on silicon.** It
configures (DONE) but answers every SPI command with a fixed
`04 85 42 25 42 25`; the RTL simulates correctly, and the same RTL built with
`synth_gowin -noalu` answers correctly on the bench. Not the M59 zero-bit VCC
pips (none new) and not the sclk global route (same as M64i). The reseeded
carry-chain build (`work/m65_seed2`) has not been benched, so whether it
depends on placement is unknown. `work/m65_noalu` is the working build.

### M65c on the bench: 19 of 21 trigger scenarios (`exp22_stability.py --trigger-only`)

Image `guest-cap3c-coldtrace`, log + frames `fpga-support/snapshots/exp22_cap3c.*`.
CH1 bit 7 fix confirmed: DAC1 1200..3400 gives raw 0, 52, 105, 143, 168, 220, 255.
PASS: NORMAL on sines and slow squares at 0x0E..0x12, hold above level,
resume, SINGLE, AUTO, un-rotation, trigger position, every negative control.
FAIL: EDGE rising, EDGE falling. In each, the only wrong record is the first
one grabbed, left on screen from before the settings change.

**Cause: our cycle beats with the test's 2 Hz triangle; not a mistrigger.** We
re-arm at once (cycle ~510 ms at 0x12, drive 500 ms), stock waits ~200 ms. The
same edge then wins ~6-9 records in a row, and the firmware's edge filter
rejects all of them for up to ~5 s; the suite settles for 3 s. Tested on the
same image (`exp22_cap3c_beat.*`): 2.3 and 2.7 Hz pass 4/4; 2.0 Hz fails 1/4
(phase dependent; it failed 2/2 in the suite run). Not tested: adding stock's
wait, which the model says would fix 2.0 Hz. A user would see the same stall
on a slow signal near the beat, so it is a real difference from stock.

**Second difference: PC0 strobes.** edges/(kept+dropped) = 2.00 here in every
scenario, 1.00 in three stock-bitstream regression logs (2026-10-06, 12-15,
12-16). M65 strobes after the 04 and the 05; stock gives one per pair in those
logs. EXP-54's text says two, so which read stock strobes on needs checking.

### M66 (2026-12-18, benched): edge select in the FPGA, no hold

`work/m66_edge` (`-noalu`), firmware `guest-cap3e-coldtrace`. Decision (the maintainer,
2026-12-18): do what is best for the project, not what copies stock. The EDGE
scenarios stay (a user who picks rising must see rising, promptly); stock's
~200 ms wait, which would only have moved the stall, does not.
- **Edge select, reg 0x09:** bits 1..0 = either / rising / falling, bits 7..4 =
  hysteresis in counts. Needed: in the M65c records one level is crossed 2-12
  times per record where 2 are real (noise sd 0.59, max 2.5 counts). The
  firmware writes 4 counts; its own edge filter stays on as a backstop.
- **Source, reg 0x06 bit 0:** CH1 / CH2. M65 ignored the firmware's setting.
- **Hold:** off at boot. `0D 10` gives a 198 ms one, for comparisons.
- **Strobe:** one per pair, on the 04. Settles the question above: EXP-72
  measured 1 per handover on stock and withdrew EXP-54's 2:1.
- **Firmware poll start:** fill + 5 ms on this image (fill + 100 for stock's).
- **Timing:** the diagnostic byte is registered one edge early; without that the
  mux into `so_q` limited SCLK to ~63 MHz against the 60 MHz bus. Now 163 MHz
  (osc domain 99 MHz against 25). Earlier logs' 140-220 MHz did not list that
  path. 1604 LUT4 (69 %).

TB negative controls all fail as they should: edge bits ignored (3 checks), no
hysteresis (wrong edge on the noisy ramp), source ignored, two strobes.

**CORRECTION to the beat explanation above.** "Stock's wait makes the edges
alternate" was too simple: stock's own filter-off logs have long runs
(`rrrrrrrrrrrr`, `ffffffffffffffrrr...`). The level is off the triangle's
centre, so the crossings are ~178 / ~322 ms apart. An event model
(`work/m66_edge/beat_sim.py`) gives, per EDGE scenario at 2.0 Hz, ~0.89 passing
without the hold and ~1.00 with it; averaged over asymmetries of 0 and +/-40 ms,
the hold drops 2.3 Hz from 1.00 to 0.76 and 2.7 Hz from 1.00 to 0.50.

**M66 on the bench** (unit #1, `guest-cap3e-coldtrace`, image sha256 b951ee01;
logs `fpga-support/snapshots/exp22_cap3e*.log`, `m66_bench.log`):
- Edge: rising and falling 8/8 at 2.0 (twice), 2.3 and 2.7 Hz; the MCU filter
  dropped 0 records in every scenario.
- Source CH2 (CH1 2.0 Hz, CH2 2.7 Hz triangles): anchored 8/8 rising, 8/8
  falling; the other channel 0/8. Source CH1: 8/8, 8/8, other 1-2/8.
- Handover interval, 201.2 Hz sine, NORMAL (stock = EXP-72): 0x0E 31 ms (26 at
  pollgap 10) vs 223; 0x0F 46 vs 244; 0x10 87 vs 284; 0x11 210 vs 408; 0x12 415
  vs 613. I.e. fill + 5 ms. 1.00 strobes per handover, 0 timeouts.
- Hold on (`0D 10`, EXP-72's polling): 228 and 612 ms at 0x0E / 0x12, against
  stock's 223 and 613.
- First suite run 20/21. The failure was the edge-filter-off control: either
  edge at 2.0 Hz gave 24/24 falling (cycle locked to the drive, as the model
  says), and both edges at 2.3 and 2.7 Hz. The control now falls back to 2.7 Hz
  (`alt_f`); no other scenario changed.
- Full suite rerun on the same image: **21/21**, exit 0
  (`exp22_cap3e_full.log`; the control took the 2.7 Hz path).

## 2026-12-18 — M67: peak detect and time-ordered records (reg 0x0A)

`work/m67_peak` (`-noalu`, 1534 LUT4 = 66 %, sclk 141 MHz, osc 99 MHz).
- **bit 0, peak detect:** sample pairs hold min (even) and max (odd) over every
  ADC sample of two sample intervals. The trigger compares every ADC sample and
  the event's pair is 512/513. A min/max stream can't be the trigger input: it
  reads a falling step as low-then-high (TB negative control "slowtrig").
- **bit 1, time order:** a held record is read oldest first, trigger at 512. The
  firmware stops looking for the seam; `fpga unrotate off` clears the bit.
- Changing bit 0 restarts the fill. The TB first missed this (the mutation
  passed); T13 now covers it.

Bench, unit #1, first image (`guest-cap4-peak-coldtrace`, log `m67_bench.log`):
100 Hz pulses at 0.1 % duty (nominal 10 us, width not measured) at 2.5 kS/s:
0/41 per record without, 41/41 with. 250 kHz sine at 2.5 kS/s: spans 8-20
counts without, 109 with. NORMAL triggers on the pulse, pair 512/513, 5/5.
50 Hz sine 102 vs 105 counts. **Bug found:** in AUTO the first record after
switching on was part old format (free-run fallback during the refill). Fixed
in the firmware by restarting AUTO's budget at the switch. Benched on
`guest-cap4b-peak-coldtrace` with the same toggle test (250 kHz sine, 0x12):
mixed first records 8/10 before, 0/10 after; switching off 0/10 both times.
All peak-detect bench checks then pass (`m67b_bench.log`), 41/41 pulses in 6/6.

## 2026-12-18 — the build is reproducible (public `fpga/` folder)

The design now builds from a fresh clone in an empty Ubuntu 24.04 container with
no vendor software. First attempts gave a different bitstream per toolchain
install: nextpnr itself is deterministic (40/40 runs identical), but
`gowin_arch_gen.py` iterates over Python sets, so the chip database depended on
the hash seed. With `PYTHONHASHSEED=0` the container (gcc 13) and this host
(gcc 15) give the same file, sha256 `2bd20b83...`. That is a new placement of the
M67 design; the one benched earlier was `efcd6825...`.

Benched the same day, unit #1 (`guest-cap4d-peak-coldtrace`): peak detect tests all
pass (41/41 narrow pulses in 6/6 records, 0 without; 250 kHz sine at least 106
counts in every pair; 0 SPI3 timeouts), no mixed record in 20 format switches, the
Acquire key and readout checks all pass, trigger suite 21/21 (its edge-filter-off
control phase-locked at 2.0 Hz and showed its mix at 2.7 Hz, as built in).
