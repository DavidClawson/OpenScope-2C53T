# Screen pass: Scope, Time view

| | |
|---|---|
| **Image** | `coldtrace` or `coldtrace-meter`, plus the build line from Settings → About or the `version` shell command |
| **Tier** | 0 for §1–§4; 2 (a signal on CH1) for §5 |
| **Time** | ~20 min |
| **Theme** | Run once in Dark Blue. The theme sweep is its own page. |

Rewritten for the softkey UI (P2, 2026-12-15): the four keys under the screen do what the bar
above them says, and CH1/CH2 open a channel menu. Older reports used the pre-softkey key map.

Mark each row **✓** (as expected), **✗** (wrong: say what you saw), or **?** (works, but confusing:
say why). "Expect" is what's *right*. Where the code read predicts otherwise, the finding is
named (F-numbers, [findings.md](../findings.md)). Your result confirms it or retires it.

## 1. Arriving

| ID | Do | Expect | Result | Note |
|---|---|---|---|---|
| ST-01 | Power on | Splash, then the Scope screen within ~2 s; a brief animated "DEMO" trace that disappears when real data arrives | | |
| ST-02 | Look at the top bar, the measurement strip and the softkey bar (bottom) | Top: badge `1` + `<V/div> DC or AC`, badge `2` + the same, `H:<time/div>`, the trigger state (`Auto`/`Trig'd`/`Wait`/`Ready`/`Done`/`STOP`) and the source + edge (`1^`) in the source channel's colour, battery; the selected channel underlined. Strip: one row per channel, badge + Freq · Vpp · Vrms · Duty. Bottom: `Arrows V/div` · `Measure Pick >` · `Trigger Auto >` · `View Time`. Readable, nothing overlapping | | |
| ST-03 | On a fresh/erased unit only | Usable V/div and time/div labels, not `--` (**F43** predicts `--` and `H:--`) | | |
| ST-04 | Look at the top-left of the plot | Nothing: the `CH1` label is gone and `SPI3:OK n` is only in debug-overlay builds (U02, slice 2) | | |
| ST-05 | Watch it for 10 s with nothing connected | The two traces keep moving (noise), clearly more than a few frames per second | | |

## 2. Each button, once

| ID | Do | Expect | Result | Note |
|---|---|---|---|---|
| ST-10 | CH1 | Popup `CH1 selected`; the CH1 menu: `CH1 Coupling` · `Probe` · `< Back`. **Coupling**: popup `CH1 AC`, top bar AC; again `CH1 DC`. Never GND. | | |
| ST-11 | CH1 again (menu open), then CH1 once more | `CH1 off`: trace gone, grey `1 off` in the top bar; then `CH1 on` with its menu. Same for CH2 | | |
| ST-12 | CH1 menu → **Probe** | Popup `CH1 probe 10X`; V/div label ×10. Again: back to 1X. **< Back** returns to the main bar | | |
| ST-13 | UP ×3, then DOWN ×3 | Popup and top bar step through V/div labels. `~` on provisional ranges, `--` on uncalibrated; never a blank or a stale label | | |
| ST-14 | RIGHT ×3, then LEFT ×3 | `H=` steps: `500us`, `1ms`, `2ms` … (codes 14+; `641us`, `1.28ms`, `2.56ms` on images before 2026-12-29). The popup fits its box (**F20**). | | |
| ST-15 | **Arrows** (MOVE) ×3 | Popups in order: `UP/DN: Trig level` → `UD/LR: Position` → `UP/DN: V/div  LT/RT: Time`; the key's value follows (`Trig lvl`, `Position`, `V/div`) and is lit orange while not `V/div`. Each fits its box (**F20**). | | |
| ST-16 | **Trigger >**, UP ×4 | Popup `Trig +20 code …`; a dotted level line moves up on CH1; **Level** shows the new code | | |
| ST-17 | **< Back**, Arrows to `Position`, RIGHT ×3 | Popup `Trig at x=…`; the trigger position moves right | | |
| ST-17b | Arrows on `Position`, a sine on CH1; UP ×5, then DOWN ×5 | Popups `CH1 pos +0.2 div` … `+1.0 div`: the trace, its `1` ground marker and the dotted trigger line move up one division together, and **Level** keeps its volts. DOWN ×5 brings them back to `+0.0 div`. With Autofit on: `V pos: Autofit is on` | | |
| ST-17c | Settings › Oscilloscope Settings › Softkeys: Auto-hide. Arrows to `Position`, wait for the bar to hide, then UP | The arrows still move the position (popup `CH1 pos +0.2 div`), not V/div. While Arrows is not on `V/div`, the selected channel's box in the top bar ends in a `Pos` tag (`Lvl` on the level, in the same box whatever the trigger source); back on `V/div` the tag goes. | | |
| ST-18 | OK | `STOP` badge; the trace freezes. Press UP: it should stay frozen (**F06**). OK again: `RUN`. | | |
| ST-19 | **Measure >**, **Cursors** ×4 | Time → Volt → Time+Volt → off. Each shows its readouts (dt, 1/dt, dV) legibly (**F16**). | | |
| ST-20 | With cursors on: UP, LEFT; then **< Back** and **Arrows** | UP moves the active cursor; LEFT/RIGHT switch cursors; `Arrows` reads `Cursors`, and pressing it turns them off (`Cursors off: V/div`) | | |
| ST-21 | **View** (PRM) ×5 | FFT → Split → Waterfall → X-Y → back to Time; the bar changes to `Window · Trigger > · View` in the FFT views and `Trigger > · View` in X-Y | | |
| ST-22 | SAVE | A clear message that saving isn't available, fitting its box (**F20**) | | |
| ST-23 | AUTO, or **Measure >** → **Mask** (nothing connected) | `MASK: teach 8`, then a refusal or a teach that never finishes. Whatever it does, it says so. Again cancels. Once taught the key reads **Stop**, then **On**, then **Off**; the Measure menu's other keys never move | | |
| ST-24 | MENU (from inside a menu) | Goes to Meter; coming back to Scope shows the main bar | | |

## 3. Reading the screen

| ID | Look at | Expect | Result | Note |
|---|---|---|---|---|
| ST-30 | Top bar's trigger state in NORMAL with nothing connected | `Wait`, not `Trig'd` (**F05**, fixed in slice 2) | | |
| ST-31 | Ground markers `1` and `2` on the left edge | Each at its own channel's 0 V, or absent (**F44**) | | |
| ST-32 | Labels inside the trace area (trigger arrow, ground markers, MATH) | Still there after 5 s of live trace (**F17**; `CH1`, `SPI3:` and the mode badge left the trace area in slice 2) | | |
| ST-33 | Measurement strip, each **Measure → Readout** preset (Basic, Levels, Timing) | Readable; `--` when unavailable; values change with the signal several times a second without a button press (**F18**, fixed in slice 2); Levels: +Pk + −Pk = Vpp | | |
| ST-34 | Fonts | Nothing clipped or overlapping anywhere on the screen | | |

## 4. FFT views

| ID | Do | Expect | Result | Note |
|---|---|---|---|---|
| ST-40 | View to FFT. **Window** (SELECT) ×5, UP, DOWN, LEFT, RIGHT | Window name cycles; reference level and zoom respond. The top bar shows FFT details. | | |
| ST-41 | In FFT, press OK | A visible STOP indication (**F19**) | | |
| ST-42 | In FFT, press CH1, **Coupling**; then **< Back**, View back to Time | Coupling popup shown in FFT, not stale later in Time view (**F15**) | | |
| ST-43 | Time view: cursors on; View to FFT; press UP | UP changes the FFT reference level, not a hidden cursor (**F37**) | | |
| ST-44 | X-Y view, then back to Time | Time view unchanged: same trace position (**F38**) | | |

## 5. With a signal (tier 2): 1 kHz sine, 2 Vpp, on CH1

| ID | Do | Expect | Result | Note |
|---|---|---|---|---|
| ST-50 | Set CH1 to `643mV` (range 5), `H=641us` | A still, stable sine. Freq ≈ 1.00kHz, Vpp ≈ 2 V in the strip | | |
| ST-51 | The ▼ marker at the top | Sits on the trigger crossing | | |
| ST-52 | Trigger menu → **Mode** → Normal, level above the signal | Trace holds; the top bar says `Wait` | | |
| ST-53 | **Level** (50%) | The level lands mid-signal; trace resumes | | |

**Report:** the issue form ("Test report"), or a comment on the tracking issue. Include the ID of
every ✗ and ?, a photo where it's visual, and the build line.
