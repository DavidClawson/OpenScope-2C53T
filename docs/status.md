# What works, and how well

> ### ⚠️ This is development firmware — don't depend on it for real measurements
>
> **Back up your factory calibration before your first flash.** Every unit carries its own calibration in one 4 KB page of MCU flash (`0x08006000`), and OpenScope images overwrite it. Nothing we hold can regenerate it ([#28](https://github.com/DavidClawson/OpenScope-2C53T/issues/28)). It is a one-time step of a few minutes, and it cannot be done after the fact: [how](install.md#back-up-your-factory-calibration-first).
>
> **The scope captures, and both axes carry measured numbers, but few units have checked them.** All 21 time settings are measured. Vertical ranges 4–7 are measured on two units and 0–3 on one; 8–9 are provisional and marked `~`. On bench unit #1, ranges 6–9 agree with a multimeter within 2.4%. Since 2026-12-29 the **grid is drawn at a fixed scale by default**: a division is the round volts/div on the badge (10 mV to 10 V at 1x) and the time/div is unchanged; images built before that autoscale the trace, so a division there does not mean the printed volts/div. What is *not* settled: whether 0 V sits on each channel's centre line on every range (a centred baseline is armed at boot and checked on range 5). If you need a scope you can trust unsupervised today, stay on stock.
>
> **The multimeter works, but treat it as unverified on your unit.** On bench unit #1, DC volts, AC volts and resistance agree with a reference meter within 0.35%. Current has no such check under OpenScope yet, and your unit may differ. **Use it alongside a known-good meter**, the way you would with any unfamiliar instrument, and don't trust it alone for anything that matters.
>
> Flash it to help develop it, to explore the hardware, or because the reverse engineering interests you. A [dual-boot switcher](https://github.com/DavidClawson/OpenScope-2C53T/pull/16) lets you keep stock and switch between them.

## Feature maturity

Every feature sits at one of five stages. The stages are cumulative, and the
last two exist because this project has repeatedly shipped a number that was
plausible, stable and wrong.

| | Stage | What it means |
|---|---|---|
| **S0** | Written | Code and host tests exist. Nothing on the device reaches it — it is compiled and garbage-collected out of the image, or it draws from a synthetic source. |
| **S1** | Wired | Reachable on the device and fed by real hardware data. |
| **S2** | Measured | Checked on the bench against a known input, with the number and the method written up in [`docs/experiments/`](experiments/). |
| **S3** | Guarded | A regression test would catch it breaking — ideally with a negative control, or data held out from whatever was tuned. |
| **S4** | Polished | The UX has been considered: legible, responsive, and honest when it cannot answer. |

Nothing is at S4 yet. This table is the backward-looking half — where each
feature stands. The forward half — what would promote each one, and what
should exist that doesn't — lives in [`docs/specs/`](specs/), one
reviewable promotion-ladder spec per feature.

| Feature | Stage | Where it actually stands |
|---|---|---|
| Cold-boot FPGA configuration | **S2** | Bit-banged SSPI only. The same bytes through the SPI3 peripheral are still silently discarded. |
| Live capture, CH1 | **S2** | Reproducible across power cycles on bench unit #1; v0.4.0 also captures live on unit #3 (V1.4) and on the unlabelled early board. |
| Live capture, CH2 | **S2** | Armed at boot in `guest-coldtrace` (EXP-38): a fresh boot reads CH2's own tone beside CH1's, no shell command. The CH2 attenuator ladder has not been re-measured since arming. |
| Vertical scale (volts/div) | **S3** | One table from two units (#112, v0.5.0): ranges 4–7 measured on both, 0–3 on one, 8–9 provisional and marked `~`. Checked against a DMM on bench unit #1 (2026-12-08): ranges 6–9, both channels, within 2.4% and linear. |
| Horizontal scale (time/div) | **S3** | All 21 timebase codes measured and fold-tested against a crystal-locked source (#75, v0.5.0). On bench unit #1, `fpga scope freq` reads a JDS6600 within 0.09% from 500 Hz to 500 kHz. With our own FPGA design (experimental), all 21 were measured again on that unit (2026-12-19, `scripts/speed_bench.py`): within 0.02% on both channels, up to 125 MS/s. Its one different rate is 62.5 MS/s where stock has 50. The UI button reaches the FPGA as of 2026-08-19 — before that it moved a label and nothing else. |
| Freq badge | **S3** | Spectral, with a held-out fixture and a bin-stratified assertion. Refuses on torn records instead of guessing; answers ~87% of bench captures and has never been wrong on them. |
| Vpp / Vrms / Period badges | **S2** | Bench-validated against a commanded sine, 3 ranges × 2 codes (EXP-19, 2026-08-20): Vrms within 3.8%, frequency-derived Period within 0.2%, Vpp within 7% with a small residual positive bias (peak detection reads high on a noisy record even after percentile trimming — Vrms is the number to trust). Same-source circularity means this is pipeline+linearity, not absolute volts. Duty passed its host battery but has not faced a commanded duty cycle yet. |
| Input bandwidth | **S2** | About 54 MHz or more (−3 dB) on both channels, ranges 0–8, on bench unit #1 with a JDS6600-60M (EXP-101, 2026-12-19). CH2 rolls off a little earlier than CH1. The generator's own ±10% could hide a true figure as low as 44 MHz on CH2. |
| Trigger level | **S2** | Digital, SPI3 register `0x08`. The comparator fires at code − 28 on ranges 5 and 7 alike (EXP-56). Set from the device: the **Trigger** softkey menu hands **UP/DOWN** to the level (its **Level** key sets 50%), and the marker sits where the hardware fires (bench-checked on unit #1). One converter step a press, faster while held; with our own FPGA design in Average, 1/8 step. |
| Trigger modes, edge, position | **S2** | AUTO / NORMAL / SINGLE, Rising / Falling (a firmware filter — the FPGA fires on both edges, EXP-55), and horizontal position (**Arrows** softkey to *Position*, **LEFT/RIGHT**; trigger at mid-screen by default). Mode, source + edge (**Slope**: CH1 or CH2, SPI3 register `0x06`, EXP-72) and level are on the **Trigger** softkey menu; OK re-arms SINGLE. Captures are time-ordered with the trigger in the middle. Guarded by `scripts/exp22_stability.py --trigger-only`, 21 scenarios with negative controls. |
| Settings persistence | **S2** | Commissioned on hardware 2026-08-20: first record ever written to the W25Q, then restored — and pushed into the FPGA — across three consecutive power cycles. Until that day every write was refused by a build-time interlock (`SETTINGS_PERSIST_WRITES=0`) no bench build had ever enabled, so this row previously said "real" while zero records existed — the matrix's first *over*statement. **Documented gap** (still true): a change carries only if a later button press or an orderly power-off follows it. |
| Multimeter | **S3** | `guest-coldtrace-meter` drives every function. On bench unit #1 against a reference DMM (2026-12-15): DCV +0.1%, ACV within 0.35% at 20 Hz–1 kHz, 3 MΩ within 0.03%, continuity at stock speed. The host test suite replays the decoder against 188 frames with stock's own readings (#125). `guest-coldtrace` reads DC volts only. |
| Signal generator | **S1** | Works on the GEN jack on unit #1: 1 Hz to 25 kHz, four waveforms and 0.5 to 3.3 Vpp, measured with the scope's own CH2 (EXP-103, 2026-12-19). Not yet checked against a separate instrument or under load. Under stock V1.2.0 one unit's has, against a Brymen BM869s (#122): 52 Ω of output impedance, 1.0527 V RMS for the 3.0 V sine, a 1 Hz setting that plays 2.2 Hz — [reference measurements](reference/stock_v120_measurements.md#signal-generator). |
| Screenshot capture (BMP) | **S0** | **Corrected 2026-10-03 — this row said S1, "has a call site and writes to flash"; neither was true.** `src/util/screenshot.c` has no caller and nothing writes the stock FAT volume. SAVE printed `SAVED #n` and saved nothing; it now says `SAVE: not in this build`. Screenshots work over USB: `scripts/screenshot.py` (CRC-verified, needs a held screen). |
| Rendering path | **S3** | Flicker-free column compositor with a redraw gate. Display stability is bench-measured through the real render path (EXP-22, 2026-09-03): both channels driven, amplitude/frequency/phase varied, 11/11 scenarios lock to ≤1 px, with an on-hardware negative control that correctly fails. Since 2026-12-29 the trace is drawn at a **fixed scale** by default, so a vertical division is the round volts/div the badge prints (Settings › Oscilloscope › Vertical: Fixed / Autofit). Bench check pending. |
| FFT spectrum + waterfall | **S2** | Analyses the live capture (2026-09-22): peak bins exact at three measured timebases, header in Hz on measured codes and refused elsewhere, labels legible on the screen. Whole-record input is time-ordered since v0.4.0. |
| Math channels | **S0** | Fed a hardcoded sine LUT and square wave. |
| Bode plot | **S0** | A generated demo response of a first-order low-pass. Two real ones to check it against when it measures, taken on one unit under stock V1.2.0 with the parts' values by a bench meter (#122): [reference measurements](reference/stock_v120_measurements.md#two-rc-low-passes). |
| Protocol decoders (UART/SPI/I2C/CAN/K-Line) | **S0** | No call sites. |
| Auto-measurements engine (`measurement_compute`) | **S0** | Still has no caller — superseded by `scope_measure.c`, which drives the badges above. Its one unique quantity (rise/fall time) is unwired; the rest is scheduled for deletion (see the spec). |
| Waveform pass/fail (mask) | **S3** | Taught from N captures, aligned on the hardware trigger, refuses records it cannot compare. On unit #1 (EXP-69, twice): 0 false fails in ~40 records; +30% amplitude and +5% frequency failed every record; a trigger-level change was refused rather than scored; stop-on-fail holds the failing capture with its failing columns in red. From the buttons: **Measure** → **Mask** teaches / clears, **Arrows** → *Mask tol* sets tolerances, **Measure** → **Mask** again switches stop-on-fail (Stop → On → Off), **OK** resumes after a held failure; bounds are drawn on the trace. Guarded by `scripts/bench_regression.py` ([spec](specs/scope/mask-pass-fail.md)). |
| X-Y display | **S1** | Reachable in the scope (**View** softkey); leaving it restores both offset references (#116, bench-checked). Not characterised. |
| Roll / trend | **S0** | No call sites. |
| `modules/` | **S0** | 17 guided-procedure files across four trades, with a provisional schema ([`modules/README.md`](../modules/README.md)) — but no loader: nothing in the firmware reads them. |

## Sharp edges — read before trusting the screen

- **v0.4.0 and earlier: SAVE in scope mode silently changes CH1's input path, and the coupling buttons change only the label.** SAVE toggled the PC12 relay (direct vs ~30× attenuated, normally set by the range), leaving volts/div wrong until the next range change. CH1/CH2's DC/AC/GND cycled a label while the AC/DC relays stayed DC. Fixed in v0.4.1: SAVE does nothing and says so, coupling drives the relays with readback (GND removed, since no ground path is known), the probe setting scales the readouts and the 20M limit says `n/a` (EXP-70). If you are still on v0.4.0, don't press SAVE in scope mode, and treat the coupling label as "always DC".
- **Own FPGA design (experimental), images built before 2026-12-19: AUTO shows a broken trace when the trigger level misses the signal.** It read the memory while the FPGA was still writing it. At 5 MS/s and above the trace was unusable, with false spikes (EXP-101). Fixed: AUTO now asks the FPGA for a whole record ([EXP-102](experiments/2026-12-19-102-auto-whole-records.md)).
- **Stock's FPGA design (every release image), images built before 2026-12-20: the same broken AUTO trace when the level misses the signal**, torn into up to 12 pieces at 12.5 MS/s and above. Fixed: AUTO moves the level into the signal for one whole record, then puts yours back ([EXP-104](experiments/2026-12-20-104-auto-on-stocks-design.md)). Same images: at 500 S/s a level or timebase change straight after a timebase change was refused; fixed. Still open: at 50 MS/s some triggered records hold short blocks of old data; at 500 S/s about 1 AUTO record in 5 on the level has a jump between triggers; a 2 Hz signal at 12.5 kS/s can show one or two untriggered records in AUTO.
- **Images built before 2026-12-21: CH2 can show CH1's signal.** With scope mode entered while CH2 was off, CH1 is routed into both converters, and switching CH2 on with its key left it that way until scope mode was entered again (reported by sbarisic, #28). Fixed: the CH1 and CH2 keys set the routing, and `status` prints it as the pins read (`scripts/ch2_routing_check.py`).
- **Images built before 2026-12-29: the vertical graticule is not the volts/div label.** The renderer autoscaled every frame from the buffer's own min/max, and the label printed each range's 32 counts (637 mV, 1.27 V). Since then the label is a round step (500 mV, 1 V) and the trace is drawn at that scale by default, the old autoscale being Settings › Oscilloscope › Vertical › Autofit (not saved; every boot starts on Fixed). Not yet checked on the bench: that 0 V sits on each channel's centre line on every range. Fixed scale centres ADC 128, where the boot offsets park a centred baseline; a range whose baseline is elsewhere shows the trace moved by that much, and a large DC offset can push it off the band, as on any scope at a fixed volts/div.
- **Only the bit-banged configuration path works.** Stock configures the same part over hardware SPI, so this is an unexplained gap, not a property of the peripheral.
- **On v0.5.0 and earlier, the USB debug shell doesn't appear on every build.** `make` and `make guest` images lost it because USB was switched on before anything could answer the computer. Fixed on 2026-12-16 ([EXP-100](experiments/2026-12-16-100-usb-connect-before-scheduler.md)).

The story of how we got here — including the six weeks lost to a mis-clocked register read, and the several confident hypotheses that turned out to be wrong — is in the [devlog](devlog/).

## Working on hardware today

The short version; see [Feature maturity](#feature-maturity) above for how far each one has actually been taken.

- **Live oscilloscope capture from a cold boot** (the `guest-coldtrace` builds) — MCU-driven FPGA configuration, engine arm, and per-channel `0x04`/`0x05` readout
- **Measured volts/div and time/div**, with uncalibrated ranges labelled `--` rather than guessed
- **Triggering from the buttons**: AUTO/NORMAL/SINGLE, level, Rising/Falling, and horizontal position with pre-trigger capture (v0.4.0)
- **FFT and waterfall on the live capture**
- **Waveform pass/fail masks** — teach from good captures, judge every later one, stop on a failure (v0.4.1)
- **Live measurement badges** (about 4 updates a second), **STOP that holds the trace**, and a scope that no longer freezes on clipped, flat or wrong-edge inputs (v0.5.0)
- **A scope you drive with softkeys**: Arrows, Measure (cursors, mask, readout), Trigger (mode, source + edge, level, 50%) and View along the bottom; CH1/CH2 turn a channel on, open its Coupling / Probe menu, and turn it off. A measurement strip under the trace shows four live values per channel (Basic, Levels or Timing), and the top bar shows what the trigger is doing (Auto, Trig'd, Wait, Ready, Done) (v0.6.0-rc1, a pre-release)
- **Softkeys that hide for a full-height trace**, off by default ([v0.6.0-rc2](https://github.com/DavidClawson/OpenScope-2C53T/releases/tag/v0.6.0-rc2), a pre-release)
- **A meter you drive with softkeys**: Big, Limits, Graph, Stats and Fuse views, Hold and Relative; every function in `guest-coldtrace-meter`, checked against a reference DMM (v0.5.0)
- **Charge screen on USB and stock-like power-off**, and **Startup on Boot** honoured (v0.5.0)
- 4 navigable UI modes: oscilloscope, multimeter, signal generator, settings
- 4 color themes, variable-width bitmap fonts at 4 sizes
- FreeRTOS with display + input tasks; 15/15 button matrix at 500 Hz
- Settings that survive a power cycle, to external flash
- Battery monitor, soft power management, watchdog and health monitoring
- USB HID bootloader for closed-case firmware updates

## Seeing live waveforms today

> **Before the first flash, back up your factory calibration** — [how](install.md#back-up-your-factory-calibration-first). The image below overwrites the page that holds it, and a copy cannot be made afterwards.

`make` and `make guest` do *not* configure the FPGA and will *not* capture. Use `guest-coldtrace`, or one of the builds based on it (`guest-coldtrace-meter`, `guest-ownfpga-coldtrace`):

```bash
cd firmware && make guest-coldtrace
python3 ../scripts/iap_flash.py     # MENU + tap Power → upgrade mode → detect → flash
```

`guest-coldtrace` is a **guest image**: it links at `0x08007000` and runs under the FNIRSI *stock* IAP bootloader (the `MENU + Power` upgrade mode described [below](install.md#restoring-stock-or-flashing-via-usb-c-macos--linux)), rather than under our HID bootloader. It flashes with the case closed and never touches the factory bootloader. The 224 KB SRAM option byte it needs is already set on any unit that has ever booted FNIRSI's own firmware, so ROM DFU is not needed in the usual case — see Path A in [First-Time Hardware Setup](install.md#first-time-hardware-setup). Power-cycle the device, open scope mode, and probe something slow (a few Hz). The firmware ships a synthetic demo square wave as a fallback — **when the demo trace disappears, you are looking at real samples.**

Three caveats, stated plainly:

- The **multimeter in `guest-coldtrace` reads DC Voltage only**, alongside the scope (EXP-23), using the meter chip's own auto mode. For every meter function, build or download **`guest-coldtrace-meter`**: it carries [@Stlkv](https://github.com/Stlkv)'s command header and display decoder ([#33](https://github.com/DavidClawson/OpenScope-2C53T/pull/33), [#35](https://github.com/DavidClawson/OpenScope-2C53T/pull/35)) and, as of v0.5.0, reads DC volts, AC volts and resistance within 0.35% of a reference DMM on bench unit #1.
- v0.4.0 has run on **three units across both known board revisions**: bench unit #1 and [@mquerostudio](https://github.com/mquerostudio)'s unit #3 (both V1.4), and [@saulvalenzuela23](https://github.com/saulvalenzuela23)'s early unlabelled board ([#37](https://github.com/DavidClawson/OpenScope-2C53T/issues/37)). Bench unit #2 is [@Stlkv](https://github.com/Stlkv)'s V1.4, which ran development builds.
- **It is not the default `make guest` boot path yet.** Folding it in is on the roadmap.
