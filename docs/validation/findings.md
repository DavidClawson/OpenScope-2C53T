# Findings from the inventory (2026-10-05)

Building the [inventory](inventory.md) meant reading every screen's code. That turned up
defects before anyone pressed a button. Each one below is a **prediction from code** until a
checklist run confirms it on a device. Mark it `confirmed`, `not reproduced` or `fixed` as
runs come in.

**Confidence:** **read** = re-checked directly in the code (the line is unambiguous).
**predicted** = follows from rendering or timing order, so it needs eyes on the device.

**Severity:**
- **S1** misleads the user about a measurement.
- **S2** a control or screen doesn't do what it says.
- **S3** cosmetic or legibility.
- **D** documentation only.

## A. Shows something that isn't real

| # | Sev | Finding | Conf | Where |
|---|---|---|---|---|
| F01 | S1 | **Math overlay draws a built-in sine/square, not CH1/CH2.** No DEMO label, and the setting is saved, so it comes back after a reboot. | read | `scope_ui.c:1645-1681` |
| F02 | S1 | **Persistence overlay is fed a synthetic sine**, not captures | read | `scope_ui.c:1602-1642` |
| F03 | S1 | **Component Tester shows fixed demo results** (9.96 Ω PASS, 0.644 V …) with a PASS badge and no DEMO label | read | `component_ui.c:140-172` |
| F04 | S1 | Resistor Calculator "Measured:" is expected × 1.02, labelled as a measurement | read | `resistor_calc_ui.c:148-154, 305-309` |
| F05 | S1 | Top-right trigger badge is fixed text per mode. "Trig'd" in NORMAL even when nothing triggered. | read | `scope_ui.c:249-260` |
| F06 | S2 | **STOP only freezes the display.** Capture keeps running, and any button press while stopped redraws with the newest capture. | read | `fpga.c` (acq loop never reads `running`) |
| F07 | S2 | Startup on Boot does nothing in release (always Scope), shows "Meter" by default, and erases MCU flash on every change | read | `main.c:1032-1033, 126-163` |
| F08 | S2 | Signal generator OK does nothing and stays "OUTPUT OFF" with no explanation. **Fixed 2026-12-19:** the generator has its own converter (DAC2), so OK works in every image ([EXP-103](../experiments/2026-12-19-103-generator-dac2.md)) | fixed | `signal_gen.c`, `dac_output.c` |
| F09 | S2 | SigGen info bar always says "Sine 1.000kHz 3.3Vpp"; "Offset 0.0 V" is fixed text | read | `status_bar.c:174-178`, `siggen_ui.c:126-129` |
| F10 | S1 | Meter "Range:" label and bar-graph full scale are fixed per function, not the live range. Stats mix Ω with kΩ and V with mV. | predicted | `meter_ui.c:66-89, 1163`; `meter_data.c:312-324` |
| F11 | S1 | Fuse tester treats the reading as mV whatever the unit (1000× low on a V reading). Detail view prints the unit twice ("mA mA"). | read | `meter_ui.c:1405-1408`, `fuse_ui.c:178-182` |
| F12 | S2 | Continuity may never beep, flash or show SHORT. Shorted leads arrive as a plain number (~0.17 Ω), which isn't treated as a short. | predicted | `meter_ui.c:741-777`, `meter_data.c:1667-1670` |
| F13 | S2 | Settings → Firmware Update uses the retired HID-bootloader handshake; under the factory bootloader it probably just reboots | predicted | `dfu_boot.c:16-30` |

## B. Works but isn't drawn

| # | Sev | Finding | Conf | Where |
|---|---|---|---|---|
| F14 | S2 | **Trigger Edge row is never drawn** in Oscilloscope Settings: 8 rows, 7 fit, no scrolling. Changeable blind. | read | `settings_ui.c:56, 63, 184-185` |
| F15 | S2 | Popups render only in the scope Time view. Meter AUTO's "AUTO DMM/CANCEL/ERR" and SAVE's message elsewhere are invisible, then appear stale on the next Time view. A pending popup in FFT views forces 20 Hz full redraws. | read / predicted | `scope_ui.c:104-119, 750-777`; `main.c:695` |
| F16 | S2 | Cursor readouts (dt, 1/dt, dV) are probably painted over by the measurement badges | predicted | `scope_ui.c:1517-1593` vs layer 10 at `2242` |
| F17 | S3 | Labels inside the live trace area (`CH1`, `SPI3:`, Auto/Trig'd, trigger arrow, ground markers, MATH) vanish on the next live frame | predicted | `scope_ui.c:2299-2302, 2384-2468` |
| F18 | S3 | Measurement badges update only on full redraws (button press). Known trade-off. | read | `scope_ui.c:2472-2493` |
| F19 | S3 | No STOP indicator in the FFT views; they just freeze | predicted | `main.c:643` |

## C. Text and fonts

| # | Sev | Finding | Conf | Where |
|---|---|---|---|---|
| F20 | S3 | 14 popup strings are wider than the 200 px popup box (e.g. "UP/DN: V/div  LT/RT: Time" 284 px, "SAVE: not in this build" 231 px) | predicted (measured from font widths) | `scope_ui.c:84-87`; strings in `input_handler.c` |
| F21 | S3 | The large-digit font only has `0-9 . - + : V A k m M H z W F O`. Component Tester "2.0uF" draws as "2.0 F"; fuse Scan "NO DRAW"/"DRAW!" lose most letters. | read | `font_xlarge.c` header; `component_ui.c:198`; `fuse_ui.c` |
| F22 | S3 | About says "Custom Firmware v0.2"; no build ID on the device | read | `settings_ui.c:207` |
| F23 | S3 | About's "MENU to go back" overlaps the info bar text | predicted | `settings_ui.c:234-236` |
| F24 | S3 | Meter function index reads "N/10" for 11 functions (two show "10/10") | read | `meter_ui.c:939-955` |
| F25 | S3 | Settings title descenders may be clipped by the selection highlight | predicted | `settings_ui.c:46, 71, 126` |

## D. Themes

| # | Sev | Finding | Conf | Where |
|---|---|---|---|---|
| F26 | S3 | Night Red: secondary text 0x3000 on black is nearly invisible (unselected menu rows, hints, About). Trigger colour = CH1 colour. | predicted | `theme.c:72` |
| F27 | S2 | High Contrast: power-off countdown digit is black on navy (invisible). CH2 colour = fail colour, so mask fails on CH2 can't be seen. | predicted | `input_handler.c:1021, 1056`; `theme.c` |
| F28 | S3 | Classic Green: dim secondary text; CH1 = text colour | predicted | `theme.c` |
| F29 | S3 | FFT, Split and Waterfall ignore the theme (hard-coded black/grey/orange) | read | `scope_ui.c:2637-2880, 2949-3081` |
| F30 | S3 | Changing theme with LEFT/RIGHT leaves the status bar in the old theme until the next full redraw | predicted | `status_bar.c:25-31` |

## E. Behaviour

| # | Sev | Finding | Conf | Where |
|---|---|---|---|---|
| F31 | S2 | Resistor Calculator: the default meant to be 4.7k computes **47k**; **Violet multiplier gives ×0.1**; "Measured" survives a band change | read | `resistor_calc_ui.c:55-60, 90-96, 148-154` |
| F32 | S2 | SINGLE re-arms only on a trigger-mode change; OK doesn't re-arm | read | `fpga.c` (`single_done`, mode change) |
| F33 | S2 | A "NOT SET" timebase or trigger level leaves the UI showing the new value. Likely at codes 19-20, where the acq task sleeps longer than the 1 s park wait. | predicted | `input_handler.c:887-899, 694-703`; `fpga.c:4170-4176` |
| F34 | S2 | Meter stats and chart count OL/ERR/blank as 0, and only sample when the text changes | predicted | `meter_ui.c:612-617, 1310-1312`; `main.c:728-744` |
| F35 | S2 | `-meter` image: each function change blocks the button task 1.4-4.5 s; held arrows queue changes; LEFT/RIGHT during AUTO races it | predicted | `fpga.c:6647-6700`; `meter_autoselect.c:122-133` |
| F36 | S2 | Critical-battery shutdown counts status-bar draws, not seconds (button presses speed it up), never resets, and doesn't save settings | read | `status_bar.c:62-75` |
| F37 | S2 | Cursors left on from the Time view take over the arrows in the FFT views (invisibly) | read | `input_handler.c:676` (cursor branch first) |
| F38 | S2 | X-Y's auto-centring leaves the offset DACs moved afterwards; cycling PRM twice may corrupt the shared buffer pool | predicted | `scope_ui.c:2052, 2122-2133`; `shared_mem.c:46-60` |
| F39 | S2 | Persistence on while in an FFT view → FFT area goes blank | predicted | `fft.c:408-421`; `input_handler.c:569-585` |
| F40 | S3 | Fuse tester: Multi view hides ATO 30/35/40 A; in Scan, UP *lowers* the threshold | read | `fuse_ui.c:337-338, 510-537` |
| F41 | S2 | Sound and Light, Auto Shutdown, FPGA SPI Scanner, Factory Reset: selectable, do nothing, say nothing | read | `input_handler.c:106-148` |
| F42 | S3 | With HOLD or REL on, the meter reading drops to 2 decimals (1.6134 → 1.61) | read | `meter_ui.c:1386-1396` |
| F43 | S2 | **First impression on a fresh unit:** CH1 boots at range 3 and timebase 0x08, so both the V/div and `H=` read `--` until the user finds UP and RIGHT | read | `config.c:51-53`; `fpga.c:4757-4767` |
| F44 | S3 | Ground markers `1`/`2` both sit mid-screen and overlap; under autofit they don't mean 0 V | read | `scope_ui.c:202-237` |
| F45 | S2 | REL (relative) is unreachable; AUTO does function pick instead | read | `meter_ui.c:1213` (no caller) |

## Status after softkey UI P0 + P1 (2026-10-06)

The meter half of the redesign changed or removed these. **Fixed in code** means
"fixed in the code and seen working on unit #1"; the checklist re-run still
counts.

| # | Status |
|---|---|
| F10 | Big view has no fixed "Range:" label. Graph and Stats still use the table units. |
| F12 | **Fixed in code:** short = below a threshold (default 30 Ohm, softkey-adjustable), the same rule for beep and screen; host test `continuity_threshold_rule`. |
| F15 | **Fixed outside the scope:** popups render as an overlay in meter, siggen and settings. Inside the scope: unchanged (P2). |
| F20 | **Fixed outside the scope:** the overlay is sized to its text. Inside the scope: unchanged (P2). |
| F24 | **Gone:** the "N/10" index was in the removed Full view. |
| F35 | **Fixed:** function changes run in the meter poll task; a press is handled in 0.21 s. |
| F42 | **Fixed:** HOLD shows the text that was on screen; REL keeps the reading's decimals. |
| F45 | **Fixed:** REL is the Relative softkey. |
| MT-* | `screens/meter.md` describes the old buttons; rewrite it for softkeys (spec S2). |

## Status after the fuse view redesign (2026-10-07)

Seen on unit #1 (Build Oct 6 2026 23:56:46, `-meter` image) through the shell's
screenshots, which are quantised to a 16-colour palette, so the fuse colours
themselves are still unchecked.

| # | Status |
|---|---|
| F11 | **Fixed:** the drop is converted from the reading's own unit (V or mV); any other function shows "needs DC V". One unit per number. |
| F21 | **Fixed for the fuse view:** DRAW / NO DRAW use the 24 px font, which has every letter. Component Tester unchanged. |
| F40 | **Fixed:** the Table lists every rating (largest at the top, scrolling with the selection) and UP raises the rating or the threshold. |
| F46 | **New, fixed:** the current was mV × 10³ / µΩ, which is amps, printed as mA, so a 48 mA draw read 0 mA. `fuse_table.h`'s helper had the same slip. Host test `test_fuse` keeps the old formula as a negative control. |
| F47 | **New, fixed 2026-10-07 (Cal leads):** DC V has an input offset of about −1 mV. Shorted leads read a steady −0.9 mV (40 readings, ±0.1); open leads read about −1.0 to −1.1 mV when left still and wander −2.8…+5.1 mV when handled. On a 10 A ATO that is 114–127 mA, so Detail and Scan said DRAW with nothing connected. **Cal leads** (MOVE in Detail / Table / Scan) stores the settled mean of the last 8 frames and takes it off every drop; it refuses an unsettled reading or one over 5 mV. Bench, unit #1 (Build Oct 7 13:22:44): cal −1.00 mV, then the drop read −0.1 mV and the verdict "under 50 mA". The views also give no verdict until the last 8 frames agree within 0.5 mV + 20 % ("unsteady: probes on?", Scan WAIT). That guards against handled leads, **not** open ones: still open leads are as steady as a short. The cal lives in RAM and is lost at power-off. |
| F49 | **New, fixed before push:** the first settling check sampled the reading at redraws, but the view redraws only when the shown value changes (361 draws against 11,222 frames), so a steady short never filled the window and Cal leads refused it. It now reads the meter's own 8-frame history (`meter_data_recent_dc_mv`, under the reading's seqlock). |
| F48 | **New, open (S3):** DC V resolves 0.1 mV, which is 13 mA steps on a 10 A ATO (7.9 mΩ). Fine for finding a draw, coarse for measuring a small one. **Note 2026-12-16: stock resolves the same.** Under stock V1.2.0 the meter shows four decimals (0.1 mV) up to about 1.98 V and reads 0.0007 V at zero ([stock reference measurements](../reference/stock_v120_measurements.md)). So stock shows nothing finer either. Whether the meter chip has more to give was not checked. |

## Status after the Startup on Boot fix (2026-11-28)

| # | Status |
|---|---|
| F07 | **Fixed for "always Scope":** the images that configure the FPGA themselves (`guest-coldtrace` and its variants) inherited the scope-only boot of the stock warm-handoff builds through `FPGA_WARM_HANDOFF_TEST`; they now boot into the saved mode, and a meter boot runs the same deferred transition as the mode key. Only `guest-warmtest*` still forces Scope. Seen on my unit with Startup = Meter, after a reset: `guest-coldtrace-meter` (Build Nov 28 2026 12:05:50) booted into Continuity twice, selector `0517` echoed, `OL` on open leads, and after switching over the scope showed the generator's 1 kHz 3 V sine on CH1; `guest-coldtrace` (Build Nov 28 2026 12:06:41) booted into the meter in the same state a scope-to-meter switch gives on that image. With nothing saved, the release image (`guest-coldtrace`) now defaults to Scope, since its meter only does DC V (EXP-23); builds with the complete meter (`guest-coldtrace-meter`, the plain build) keep the Meter default. The flash write is unchanged: one 2 KB sector, rewritten only when the value changes. |

## Status after softkey UI P2 slice 2 (2026-12-16)

Seen on unit #1 (Build Dec 16 2026, `guest-coldtrace`, the image in PR "softkey UI P2
slice 2") with the JDS6600 on both inputs, driven by a bench script that reads `ui dump`
and the frame generation. "Seen" below means that run.

| # | Status |
|---|---|
| F05 | **Fixed, seen:** the top bar shows what the acquisition did, not the mode: **Auto** (AUTO, no trigger lately), **Trig'd** (a triggered record within ~2 records' time), **Wait** (NORMAL, nothing), **Ready** (SINGLE armed), **Done** (SINGLE held), **STOP**. Seen: AUTO with no signal = Auto, with a sine = Trig'd; NORMAL with the level above the signal = Wait, Level 50% = Trig'd; SINGLE = Ready, then Done on the first edge. |
| F06 | **Fixed in code by `279b81c` (2026-11-27), now seen:** under STOP the frame generation does not move (3940 → 3940 over 3 s; RUN: 3952 → 3972). |
| F17 | **Fixed for the labels that were in the live band:** `CH1` is gone, the trigger state moved to the top bar, the measurements moved to the strip, `SPI3:` only exists in `SCOPE_DEBUG_OVERLAY` builds (U02). The trigger arrow, ground markers and MATH label are unchanged. |
| F18 | **Fixed, seen:** the measurement strip (U03) sits below the live band and refreshes at ~4 Hz on a new capture, in every view. |
| F32 | **Fixed, seen:** OK in SINGLE re-arms it (popup "SINGLE: armed"), except when SINGLE is armed but has not fired, where OK still toggles RUN/STOP. Seen: Ready → Done → OK with no signal → Ready (the record the FPGA had held from before the arm is discarded, `acq_single_discards`) → signal → Done. |
| U01 | **Trigger source follows the channels, seen:** turning off the source channel (CH2) moved the trigger to CH1 (reg 0x06 = 0), and with CH2 off four Slope presses stayed on CH1; with both on they went CH1, CH2, CH2, CH1. Full height for the remaining channel is still not done. |
| U02 | **Fixed:** `SPI3:OK n` is behind `SCOPE_DEBUG_OVERLAY`. |
| U03 | **Built, seen:** a two-row strip between the plot and the softkey bar, one row per channel with a channel-coloured badge, four values, and a preset chosen with Measure → Readout: **Basic** (Freq, Vpp, Vrms, Duty), **Levels** (+Pk, −Pk, Vpp, Vrms), **Timing** (Freq, Per, Rise, Fall). The plot is 168 px (21 px divisions, still 32 counts each). Levels uses peaks measured from the record's mean, not Max/Min/Mean, because a gain-only calibration has no 0 V reference (F44). |
| new | **Trigger source:** Trigger → Slope cycles CH1 ↑, CH1 ↓, CH2 ↑, CH2 ↓ (reg 0x06, EXP-72). Seen: with source CH2, CH1 driven alone = Wait, CH2 alone = Trig'd; control, source CH1 with CH2 alone = Wait. Level 50% on CH2 wrote 134 for a 55..158 record (want 134). |
| new | **Fixed before push:** a period of 999.5 µs or more printed "1000us"; every unit now ends where its rounded value reaches the next one. Host test sweeps 1 ns to 100 s. |
| new | **Fixed before push:** the Mask key's stop-on-fail step was lost when a separate request was posted just before the teach (the mailbox keeps only the newest; `mask_req` waited 100 ms while the acq task can sleep ~180 ms). `mask_bench` H caught it: no hold, so its OK toggled the scope into STOP, and the coupling suite then measured a frozen record (5 false fails). The reset now rides in the TEACH request itself, and `mask_req` waits up to 600 ms. |
| new | **Fixed (bench script):** `mask_bench` E depended on running after the trigger suite. CH1's zero on range 5 is wherever DAC1 was left: about code 56 after a boot (a 2 Vpp sine at 0 V spans 7..108, so level 10 never crosses it), higher after `exp22_stability.py` centres range 6. Standalone after a boot, E failed 3/3. `mask_bench` now centres range 5 in its own setup: 10/10 standalone from the boot DAC1 value, and 10/10 in the regression. |
| new | **Open (design choice):** the scope image (`guest-coldtrace`) offers every meter function, but its meter reads DC V only (README, EXP-23). Picking Continuity there shows `---`, and the beep comes about 1.5 s late, both starting and stopping (David, unit #1, 2026-12-16). Same session, same shell command (`mode meter 7`): `guest-coldtrace` gave `valid=0 reading_submode=0`, stock FSM mode 0; `guest-coldtrace-meter` gave `valid=1 reading_submode=7 display=OL`, FSM mode 6. Options: hide the functions that image can't run, or say on screen which image to use. |
| new | **Fixed in code, host-tested (not yet seen on screen):** an idle CH2 could print a Duty. Its noise is ±1 count, but in 2 records of 40 captured on unit #1 a single spike stretched raw max−min to the 6-count level floor. The floor now uses the trimmed span (`pp_robust`, 2 in all 40 records). All 132 records in the two signal fixture sets keep their level (smallest trimmed span 10). Records: `firmware/tests/fixtures/scope_records_ch2_idle.txt`. |

## G. From the first live run (2026-10-06, David, unit #1, Build Oct 6 10:04:11)

User feedback, not code predictions. Each is a design change to agree, not a bug to confirm.

| # | Kind | Observation | Proposal | Status |
|---|---|---|---|---|
| U01 | control | CH1/CH2 only toggle DC ↔ AC; a channel can't be switched off | Cycle **DC → AC → OFF** (maybe Invert). One channel off: the other gets full height and the trigger source follows (reg 0x06 = trigger source, EXP-72). A press on an unselected channel first selects it. | **Built 2026-12-15 (P2 slice 1), not yet re-run:** CH1/CH2 off → on + menu; on → menu; again with the menu open → off. Coupling and probe live in the channel menu. Full height for the remaining channel and trigger-source follow are not done (source needs reg 0x06). |
| U02 | layout | `SPI3:OK n` debug counter shown on the release screen (so F17 doesn't hold for this label) | Remove from the default screen; keep it behind a debug switch | **Done 2026-12-16 (P2 slice 2):** only in `SCOPE_DEBUG_OVERLAY` builds. |
| U03 | layout | CH2's trace runs under the two measurement rows | A dedicated strip at the bottom, one row per channel, channel-coloured `CH1`/`CH2` on the left, user-chosen measurements. Outside the trace area, so it can refresh every capture (fixes F18). | **Built 2026-12-16 (P2 slice 2), seen on unit #1:** see the slice 2 status above. |
| U04 | control | In Time view TRIGGER silently cycles **cursors**. It looked like "a trigger mode with an orange line" and made the stats refresh at ~2 Hz (cursors force full repaints). In FFT views the same button cycles the trigger mode, with a popup. | TRIGGER = trigger mode everywhere, with a popup. Cursors move (long-press TRIGGER suggested). Every mode change gets a popup. | **Built 2026-12-15 (P2 slice 1), not yet re-run:** TRIGGER opens the trigger menu (Mode, Edge, Level/50%) in every view; cursors moved to Measure → Cursors; every change has a popup. |

## F. `button_manual.md` corrections

- Button list omits POWER, TRIGGER and MENU+POWER.
- Coupling is DC ↔ AC, no GND (lines 29-30, 215, 218).
- V/div and timebase step lists are nominal, not the measured labels (lines 42, 44).
- PRM cycle omits X-Y (line 93); TRIGGER in FFT views is undocumented. (The scope section was rewritten for softkeys on 2026-12-15.)
- Meter has 4 layouts (Fuse); AUTO is function pick, not REL (lines 117-118, 133).
- SigGen amplitude steps are 0.1/0.2/0.5/1/2/3.3 Vpp, not ±0.1; duty is ±10 %, not ±5 %; OK is inert in release.
- 20M Limit is `n/a` (lines 217, 220); the math list is wrong (line 230).
- Startup default isn't honoured in release (lines 208-210): fixed in the code 2026-11-28 (F07), and the manual now gives the default per build. Firmware Update isn't the HID bootloader (line 183).
- Quick-reference card: MOVE, AUTO and SAVE rows are stale (lines 280-283).
- Nowhere says which screens are demos.
