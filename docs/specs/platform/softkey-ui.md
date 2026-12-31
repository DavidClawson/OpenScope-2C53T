# Spec: Softkey UI

**Track:** platform
**Stage now:** **S1** (2026-10-06): P0 + P1 (meter) built and shown on unit #1. Scope (P2) slice 1 built 2026-12-15: bar, Trigger / Measure / channel menus, channel on/off. Slice 2 built 2026-12-16: measurement strip with presets, trigger source + live trigger state, Single re-arm. The S3 host guard exists for the scope tables (`make test-scope-softkey`).
**Champion:** David (design), Claude (implementation)

## What it is

The four buttons directly under the screen (MOVE, SELECT, TRIGGER, PRM, left to right) become
**softkeys**: a bar along the bottom edge of the screen labels each one with what it does
*here* and its current value (`Function / DC V`, `Trigger / Auto ▲`). Sub-menus replace the
bar, and the rightmost key is always `◂ Back`. The other keys keep one meaning everywhere:
- **CH1/CH2:** the channel (off → on + select; selected → off; opens its menu).
- **Arrows:** adjust.
- **OK ▶‖:** Run/Stop, Hold, or Output.
- **AUTO:** Autoset or auto function.
- **SAVE:** screenshot.
- **MENU:** mode: a tap moves to the next instrument (scope, meter, signal generator); held about 0.8 s it opens Settings.
- **POWER**

Every screen defaults to a **big, across-the-bench reading**. Every state change says what
happened in a popup, in every mode.

**Mockups:** [OpenScope softkey UI](https://claude.ai/artifact/XfcgsxJjWnw5kCNMvDAGxj): meter
(big / graph / limits), scope (time view with measurement strip, channel menu, trigger
menu) and the button map. The page is private to David until shared.

## Prior art

- **Benchtop scopes** (Rigol, Siglent, Keysight) and **handhelds** (Owon, Hantek): a softkey bar whose labels follow context; a channel button that turns its channel on, selects it, and turns it off when pressed while selected; a trigger key that opens mode/edge/source with the level on the knob; 2–5 user-chosen measurements in a strip, Vpp and Freq by default.
- **Bench DMMs:** a big main reading, with graph/trend and limit (pass/fail) views as softkey choices.

## Our angle

It fixes what the 2026-10-06 validation run and code read found (`docs/validation/findings.md`):

| Finding | What it is | Fixed by |
|---|---|---|
| U01 | No channel off | Channel button semantics |
| U02 | Debug counter on screen | Removed |
| U03 | Stats over CH2 | Measurement strip |
| U04 | TRIGGER silently toggled cursors | TRIGGER = trigger menu |
| F05 | Fake "Trig'd" | Real trigger state |
| F06 | STOP didn't stop | Run/Stop |
| F14 | Hidden menu row | Softkeys replace menus |
| F15 | Popups only in Scope | Popups in every mode |
| F18 | Stale stats | Strip refreshes every capture |
| F41 | Inert items | No label without a handler |

**The rule that makes it honest:** a softkey label exists only if pressing it does something
visible, and that's enforced by a host test.

## Hardware dependencies

None new. Constraints:
- **Static RAM:** the coldtrace image has ~110 B free, so softkey state goes on the heap (the `scope_mask` pattern).
- **Font size:** the meter's main reading needs a ~88 px digit font. Today's largest is 39 px (`scripts/generate_font.py`). That's flash only, and there's ~370 KB free.
- **Flicker:** redraws must draw over the old content instead of blanking first (the meter flash, 2026-10-06).

## Where it stands (2026-10-06)

**Built (P0 + P1):**
- **Softkey bar component** (`src/ui/softkey.{h,c}`): table-driven, `softkey_bar_valid()` enforces the label-has-a-handler rule.
- **Flicker-free text** (`font_draw_string_box`).
- **Popups in every mode:** outside the scope they're a tick-timed overlay sized to the text. The scope's own popup is unchanged.
- **Two fonts:** a 70 px tabular digit font and a 38 px unit font with Ω, µ and ° (`scripts/generate_font.py` gained `bignum`/`unit`, `--tabular`, `--spacing`).

**Meter:**
- **Big view** replaces "Full"; **Limits** (pass/fail) is new; Graph, Stats and Fuse stay, re-labelled.
- **OK = instant Hold**; **Relative** is reachable (F45).
- **Function changes run in the meter poll task:** a press is handled in 0.21 s, where it took 1.4–4.5 s (F35).
- **Continuity:** short below a threshold (default 30 Ω, softkey 10/30/50/100), with one rule for screen and beep (F12), host-tested.

**Measured on unit #1:**
- Softkey changes persist across a reboot (the first image skipped the settings hook; caught and fixed).
- Static RAM went *down* 936 B because the Full view's waveform panel was removed. New meter state is one heap block.

**Bench, unit #1, image Build Oct 6 2026 20:58:34:**
- **Final full regression: GREEN 3/3** (trigger PASS, mask 10/10, coupling 17/17).
- **On the way there:**
  - **Mask criterion H failed 2 of 3 runs.** Two quick tolerance presses landed one step short, because the acquisition task can sleep longer than the button's 100 ms ack wait. It now builds on the pending request: 3/3 mask runs plus the full run passed.
  - **One coupling run saw a cal dump differ.** It didn't reproduce in 4 runs.
  - **One full run stalled the shell for over 60 s,** during the trigger suite's centering, while the host was running five firmware builds. No reset (uptime confirms). It didn't reproduce on the clean rerun. **Unexplained**, so watch for it.
- Logs: `captures/regression/2026-10-06_Oct_6_2026_20_19_45*`, `…_p1_masktol_fix_run*`, `…_20_58_34*`.

**Fuse view (2026-10-07):** redesigned from the canvas boards FuseDetail / FuseScan / FuseTypes.
- **Show** cycles Detail → Table → Scan → Types. Types is the "which fuse is this?" page: the five types to scale, front and top, and the rating colours of the selected type.
- **Softkeys:** Cal leads / Rating (Draw-if threshold in Scan) / Show / View. Arrows adjust the second key; UP = larger. LEFT/RIGHT change the fuse type; the Types page keeps **Fuse type** on MOVE in place of Cal leads.
- **Cal leads** (F47): tips together, press; the settled mean of the last 8 meter frames becomes the lead offset, taken off every drop. Refused while unsettled or over 5 mV. RAM only.
- **No verdict until settled:** the last 8 frames must agree within 0.5 mV + 20 % of the drop; until then Detail greys the number and says "unsteady: probes on?", Table shows "?", Scan shows WAIT.
- **Drawing:** static parts once per structural change, values through opaque boxes. Measured on unit #1: 0 full clears and 0 partial clears across reading updates, ~6 ms per draw.
- **Entering the view switches the meter to DC V,** with a popup.
- **Logic** is in `src/ui/fuse_model.c`, host-tested by `make test-fuse` (150 checks, including unit #1's shorted and open-lead series).
- **Bug found on the way:** the current was 1000× low (F46).

**Scope (P2), slice 1 (2026-12-15):**
- **Layout:** the softkey bar replaces the 16 px info bar, so the plot is 192 px: 8 divisions of 24 px, still 32 counts per division, so calibration and volts/div labels keep their meaning (asserted at compile time). The plot geometry now has one home, `src/ui/scope_geom.h`; the trigger-level map in `fpga.c` and the persistence and cursor clamps used to carry their own copies of `206`. The old bar's readout (CH1/CH2 volts/div and coupling, timebase, trigger mode) moved to the top bar, plus the edge, `STOP` and a highlight on the selected channel.
- **Time view:** Arrows (the old MOVE cycle) · Measure > · Trigger > · View. FFT views: Window · Trigger > · View. X-Y: Trigger > · View.
- **Trigger menu:** Mode · Edge · Level (arrows set it while the menu is open; press = 50% of the CH1 span, through the same level->code map the register writer uses) · < Back. Fixes U04 (TRIGGER silently toggled cursors).
- **Measure menu:** Cursors · Mask (teach / cancel / clear) · Stop fail (only while a mask exists) · < Back.
- **CH1/CH2:** off -> on + menu; on -> menu; again with its menu open -> off (U01). The menu holds Coupling and Probe.
- **AUTO** was the mask key in the time view until 2026-12-21. It is now free for Autoset (P3, #68) and shows "No Autoset yet"; the mask is Measure -> Mask.
- **Arrows while cursors are on** turns them off: cursors own the arrows, so cycling the focus underneath them changed a label and nothing else (the inert-controls rule the host test enforces).
- **Host guard (S3, scope tables):** `make test-scope-softkey` links the real tables, bar, state and fonts with stubbed actions: every label has a handler, every press changes something, every label and value fits its cell, Back returns to the main bar, plus the CH-key and arrow-ownership rules. Four deliberate mutations each fail it.
- **Bench scripts:** `coupling_bench.py` and `mask_bench.py` now drive the menus; `ui dump` reports `scope_menu=` so scripts can back out before pressing CHn (which turns the channel off when its menu is open).
- **Not in slice 1:** the measurement strip (U03/F18), real trigger state (F05), Run/Stop that really stops (F06), Source (needs reg 0x06, #136), Invert.

**Scope (P2), slice 2 (2026-12-16):**
- **Measurement strip (U03, F18):** two 12 px rows between the plot and the bar, one per channel: a channel-coloured badge and four cells (label left, value right). The plot is 168 px: 8 divisions of 21 px, still 32 counts per division (asserted at compile time); the waterfall drops to 56 rows to keep its pool. The strip sits outside the live band, so `main.c` refreshes it at ~4 Hz on a new capture in every view; it does not measure from the compositor (2026-08-14: measuring there stalled acquisition). The mask verdict moved into the right half of CH2's row.
- **Readout presets** (Measure -> Readout, not saved): **Basic** Freq · Vpp · Vrms · Duty; **Levels** +Pk · −Pk · Vpp · Vrms; **Timing** Freq · Per · Rise · Fall. Levels was going to be Max/Min/Mean; a gain-only calibration has no 0 V reference (F44), so it shows the peaks from the record's mean instead (+Pk + −Pk = Vpp). Every value has a no-reading form: `--`, `clip`, or counts/samples when the range or timebase has no measurement. `src/ui/scope_strip.c` is pure formatting with a host test (`make test-scope-strip`) that checks every preset × state against the real font metrics, with a sweep that fails on any "1000us"-style unit overflow.
- **Trigger menu:** Mode · **Slope** · Level · < Back. Slope cycles CH1 ↑ → CH1 ↓ → CH2 ↑ → CH2 ↓ (source + edge in one key; a channel that is off is skipped, and turning the source channel off moves the trigger). The source is reg 0x06 through one writer, `fpga_apply_trigger_source()` (register first, the setting only if it took); the shell has `fpga scope source [1|2]`, and `ui dump` reports `trig_src=` (the setting) and `trig_src_reg=` (what is in force). Level 50% uses the source channel's record.
- **Trigger state (F05):** the top bar shows `Auto`, `Trig'd`, `Wait`, `Ready`, `Done` or `STOP` from `fpga_acq_trigger_state()` (Trig'd = a triggered commit within about two records' time), plus `1^`/`2v` in the source channel's colour.
- **OK in SINGLE (F32):** once it has captured (Done), OK arms it again; the first read after an arm is discarded, because the FPGA holds a record from before the arm (seen on the bench: OK with the signal removed went straight back to Done).
- **Measure menu:** Cursors · **Mask** · **Readout** · < Back; the keys no longer move when a mask appears. Stop-on-fail folded into Mask: Off → Teach → **Stop** (a button teach starts at stop-on-fail, the old default) → **On** (keep testing) → Off.
- **STOP (F06)** was already fixed by `279b81c`; confirmed on the bench here.
- **Debug text:** `SPI3:` only in `SCOPE_DEBUG_OVERLAY` builds (U02); the `CH1` label in the plot is gone (the top bar and strip name channels).
- **Fixed on the way:** the live compositor's grid used a literal 26 px (`% 26u`) left from before slice 1, so the live band's grid sat off the full-repaint grid on the 192 px plot. Fixed in slice 1 as `ebcc929` (computed from `SCOPE_GRID_PX`) before either merged.
- **Bench (unit #1, JDS6600 on both inputs):** a scripted run read back `ui dump` and the frame generation: 9/9 (Auto/Trig'd/Wait states, Level 50%, STOP holds, Single re-arm, CH2 source with a CH1 control, Level 50% on CH2 = 134 for a 55..158 record) plus source-follow 3/3, and `bench_regression.py` GREEN 3/3 (trigger, mask 10/10, coupling 17/17; the run before was RED from a lost stop-on-fail request, fixed, see the capture README). Screenshots of each preset in `reverse_engineering/captures/regression/2026-12-16_p2_slice2/`.
- **Not in slice 2:** full height for a lone channel, Invert, saving the Readout preset, a 0 V reference (and with it Max/Min/Mean).

**Open:**
- **Fuse view:** 0.1 mV resolution (F48); Cal leads is not saved across power-off. The screenshots are palette-quantised, so the fuse colours need a look on the real screen.
- Graph and Stats keep their old layouts.
- The `coldtrace` image offers functions it can't measure (only DC V works there); release decision pending.

## Decided / open / parked

UI feedback runs in **rounds**: an issue per round with an image to flash, a few task
questions and a close date, and the [UI / UX feedback template](../../../.github/ISSUE_TEMPLATE/ux_feedback.yml)
for anything else. This list is what each round starts from. Disagreeing with a decided
item is welcome; bring the task it gets in the way of, and it moves to **Open** for the next
round. Moved items keep their row, with the date and the reason.

**Decided**

| What | Why | Since |
|---|---|---|
| The four keys under the screen are softkeys with on-screen labels; the rightmost is always `◂ Back` in a menu | The benchtop and handheld convention; the stock fixed menus hid rows (F14) | 2026-10-06 |
| CH1/CH2, Arrows, OK, AUTO, SAVE, MENU keep one meaning everywhere (see "What it is") | A key that means different things per screen has to be relearned per screen | 2026-10-06 |
| No label without a handler: a softkey that's shown always does something visible | Ten inert controls found in 2026 (F41); host-tested | 2026-10-06 |
| Every state change says what happened in a popup, in every mode | Popups were scope-only (F15) | 2026-10-06 |
| Every screen defaults to a big reading you can see across the bench | As on a bench DMM (see "Prior art") | 2026-10-06 |
| Redraws never blank first; they draw over the old content | Blank-then-draw flickers (meter 2026-10-06, FFT 2026-12-16) | 2026-10-06 |
| Scope plot: 8 divisions, 32 counts a division, height a multiple of 8 (168 px with the bar and strip shown) | Calibration and volts/div labels keep their meaning on any layout. **The 168 px half moved to Open 2026-12-17** (#146: the bar and strip cost 54 of 240 rows), and was settled by the Softkeys setting below (216 px while hidden). **32 counts a division changed 2026-12-29** (#199): the fixed-scale view draws each range at its round step, about 25 counts. The multiple-of-8 rule stays decided | 2026-12-16 |
| Measurement strip: two rows below the plot, one per channel, four cells each, from three presets | Stats over the trace hid CH2 (U03); presets beat a 30-item picker on four keys. **Whether it is always shown moved to Open 2026-12-17** (#146, with the bar) | 2026-12-16 |
| No Max / Min / Mean until there is a 0 V reference | A gain-only calibration has no zero (F44); +Pk/−Pk from the mean instead. **Moved to Open 2026-12-30:** 0 V now comes from each unit's factory calibration page (#199), within 0.04 division from 100 mV/div up on unit #1 | 2026-12-16 |
| Trigger source and edge share one key (Slope: CH1 ↑ → CH1 ↓ → CH2 ↑ → CH2 ↓) | The Trigger menu has four keys: Mode · Slope · Level · Back | 2026-12-16 |
| Colours and fonts are chosen through the four themes, not per request | Taste varies; themes let everyone have theirs | 2026-12-16 |
| A MENU tap cycles the three instruments; holding MENU (0.8 s) opens Settings, and MENU in Settings goes back to the instrument it was opened from | #146: Settings "should [not] be a place you go often". The cost of two meanings on one key: a tap acts when the key is let go, not when it goes down (`src/util/tap_hold.h`, `make test-tap-hold`) | 2026-12-29 |
| A setting that is on a softkey has no second home in Settings | #146. Oscilloscope Settings lost CH1/CH2 Coupling and Probe and Trigger Mode and Edge; it keeps the two 20M Limit rows and Softkeys | 2026-12-29 |
| Volts/div in 1-2-5 steps, and the grid drawn at that scale by default (Settings › Oscilloscope › Vertical: Fixed / Autofit) | #146: odd steps (637 mV, 1.27 V) cannot be read off a grid. Each range's 32 counts are 1.25-1.29x a round step, so the step is that rounded down and the trace is drawn 1.27x taller; time/div follows in a second change | 2026-12-29 |
| Time/div in 1-2-5 steps (200 ns ... 50 ms) | #146: each rate's 32 samples were 1.28x a round step, so a division now holds 25 samples and the screen shows 250 (it showed 320); the trigger position and the mask count samples, the columns only paint | 2026-12-29 |
| Settings › Oscilloscope Settings › Softkeys: **Always** (default) / **Auto-hide** / **Off**; hidden, the plot is 216 px and the bar draws over the trace | #146: the bar and strip cost 54 of 240 rows. A setting keeps the labelled bar for people meeting the scope for the first time (#151). What a first press does and how long the bar stays are still Open | 2026-12-18 |
| The trigger level reads in volts: the source channel's range and probe, from its 0 V; the code only where a range has no calibration | #146: "an arbitrary number 1 to 254" (#201) | 2026-12-30 |
| Vertical position: with Arrows on Position, UP/DOWN move the selected channel a fifth of a division a press, in hardware (the channel's offset reference, stock's formula from the factory page); the 0 V marker and the trigger level move with it, and the level keeps its volts. Refused on Autofit; not saved | #146 (#202). On unit #1 one step is one ADC count on four ranges, and DC volts agree within a count at every position | 2026-12-30 |
| The arrows keep what they adjust when the bar hides; while that isn't V/div, a badge at the right of the selected channel's top-bar box says what it is (`Pos`, `Lvl`, `Tol`, `Cur`) | Bench 2026-12-30: the hide sent the arrows back to V/div with nothing on screen, so a pause turned UP from Position into V/div. The level's badge in the trigger source's box jumped between boxes as Arrows cycled and read as a channel switch, so every badge goes in the selected channel's box (#203) | 2026-12-30 |

**Open** (asked in round 2)

- Softkey wording: do the labels say what the key does?
- Noticing the softkeys (from #146): the old names are printed on the keys, so the labels on the screen weren't obvious at first. One idea: a hint the first time the scope screen opens.
- The three strip presets: are those the right measurements, in the right order?
- Trigger and Measure menus: what did you reach for and not find?
- One trigger, two channels (bench 2026-12-30): there is one trigger, and its dotted line is drawn in the theme's trigger colour whichever channel is the source, so which channel it belongs to wasn't clear. Draw it in the source channel's colour, or put `1` / `2` at its end?
- The channel keys (bench 2026-12-30): a press turns the channel on, selects it and opens its menu, as proposed on #146, so reaching Arrows from there takes a Back first. The alternative is a tap to select and a hold for the menu (`src/util/tap_hold.h`, as MENU does). Which fits the tasks people actually do?
- Hidden softkeys (from round 1, no answers yet): should the first press act or only show the bar? Is 5 s right? Should the strip hide with the bar?
- Max / Min / Mean (moved from Decided 2026-12-30): there is a 0 V reference now. Which belong in the strip presets, and in which?
- From s00500's fork (#146): the trigger menu drawn over the trace. The Arrows mode shown at the top is in, as the badge (#203).
- FFT and Split views: readable, steady, fast enough?
- Single, Stop and Run: is it clear which state the scope is in?

**Parked** (planned, not now)

| What | When |
|---|---|
| Autoset on AUTO | In review: #192 (s00500's port of their fork's) |
| Screenshot to flash on SAVE | P3 |
| Signal generator and settings on softkeys | P3 |
| Full height for a lone channel; Invert | After P2 |
| Saving the Readout preset across power-off | After P2 |
| Max / Min / Mean | Moved to Open 2026-12-30 (0 V reference from the factory page, #199) |

**Rounds**

| Round | Issue | Image | Closes |
|---|---|---|---|
| 1 | #146 | [v0.6.0-rc1](https://github.com/DavidClawson/OpenScope-2C53T/releases/tag/v0.6.0-rc1) (`308446b`) | 2027-01-06 ([summary]({{ROUND1_SUMMARY_URL}})) |
| 2 | {{ROUND2_ISSUE}} | {{RC4_LINK}} | {{ROUND2_CLOSES}} |

## Stage ladder

| Next stage | Criterion (checkable) |
|---|---|
| **S1 Wired** | A softkey bar component with a per-screen table (label, value, handler). Popups render in every mode. The meter's default screen is the big reading with `Function · Range · Relative · View`, and OK = Hold. Shown on unit #1. |
| **S2 Measured** | `docs/validation/screens/meter.md` and `scope-time.md`, rewritten for softkeys, run on a release image with no ✗ against the spec. Meter digit redraw shows no visible blank. |
| **S3 Guarded** | Host test: every softkey label in every table has a handler, and every handler changes state (no label-only keys: the inert-controls lesson). Popup-everywhere test. Bench regression unchanged. |
| **S4 Polished** | Every screen pass and workflow page passes on a release, community-run at least once. |

**Order of work:**
1. **P0 foundations:** softkey bar, popups everywhere, flicker-free text.
2. **P1 meter:** big reading, Graph/Limits views, Hold.
3. **P2 scope:** strip, channel and trigger menus, real Stop, cursors under Measure.
4. **P3:** Autoset, screenshot to flash, siggen and settings.

Each phase ships with its checklist pages updated and the bench regression green.
