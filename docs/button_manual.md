# OpenScope 2C53T - Button & Navigation Manual

Physical buttons: **MENU**, **AUTO**, **SAVE**, **CH1**, **CH2**, **PRM**, **SELECT**, **UP**, **DOWN**, **LEFT**, **RIGHT**, **OK**, **MOVE**

Emulator (`emulator/run_emulator.sh`, see `emulator/README.md`): click the key panel under the LCD, or type `M`=MENU, `A`=AUTO, `S`=SAVE (also saves a viewer screenshot), `1`=CH1, `2`=CH2, `P`=PRM, `Space`=SELECT, `T`=TRIGGER, `V`=MOVE, Arrows, `Enter`=OK. POWER has no key there.

---

## Mode Switching

Tap **MENU** to move to the next instrument:

```
Oscilloscope  -->  Multimeter  -->  Signal Generator
      ^                                  |
      +----------------------------------+
```

**Hold MENU** (about 0.8 s) to open **Settings** from any of them. Settings opens while the key is still down; a shorter press is a tap, and a tap acts when you let go of the key.

In Settings, tap **MENU** to go back: from a sub-menu to the Settings list, then from the list to the instrument you opened Settings from. Holding MENU there goes straight back to that instrument.

(Until 2026-12-29 Settings was the fourth stop of the tap cycle, #146.)

---

## Oscilloscope Mode

The four buttons directly under the screen are **softkeys**, as in the meter:
the bar along the bottom edge says what each one does, right above it, and its
current value. Inside a menu the rightmost key is always **< Back**. Softkeys
reached the scope on 2026-12-15 (softkey UI P2, spec
`docs/specs/platform/softkey-ui.md`). The top bar shows CH1 and CH2 volts/div
and coupling (the selected channel is highlighted), the timebase (`H:`), and
what the trigger is doing: **Auto** (free-running, no trigger lately),
**Trig'd** (a triggered capture just now), **Wait** (NORMAL, nothing has
triggered), **Ready** (SINGLE armed), **Done** (SINGLE captured and holding)
or **STOP**. Next to it, the trigger source and edge in the source channel's
colour: `1^` = CH1 rising, `2v` = CH2 falling.

Between the trace and the softkeys, the **measurement strip** has one row per
channel (`off` when the channel is off), refreshed about four times a second.
Measure -> **Readout** picks what it shows:

| Readout | Values |
|---------|--------|
| **Basic** | Freq, Vpp, Vrms, Duty |
| **Levels** | +Pk, -Pk (the peaks measured from the signal's mean), Vpp, Vrms |
| **Timing** | Freq, Per (period), Rise, Fall (10-90 %) |

`--` means "no reading" (a flat signal, no full cycle, no timebase
measurement). `clip` means the signal is outside the ADC's range: change V/div.
A value in counts (`cnt`) or samples (`smp`) means the range or timebase has
not been calibrated, so there is no volt or second to show. There is no
absolute 0 V reference yet, so the strip has no Max/Min/Mean in volts.
(Added 2026-12-16, softkey UI P2 slice 2.)

### Softkeys

| Button | Time view | Trigger menu | Measure menu | CH1 / CH2 menu |
|--------|-----------|--------------|--------------|----------------|
| **MOVE** | **Arrows**: what the arrow keys adjust (table below) | **Mode**: Auto -> Normal -> Single | **Cursors**: Off -> Time -> Volt -> Both | **Coupling**: DC <-> AC (the relay, read back) |
| **SELECT** | **Measure >**: open the Measure menu | **Slope**: CH1 ^ -> CH1 v -> CH2 ^ -> CH2 v (source and edge; a channel that is off is skipped) | **Mask**: Off -> Teach -> Stop (hold on a fail) -> On (keep testing) -> Off; pressed while teaching, cancels | **Probe**: 1X <-> 10X |
| **TRIGGER** | **Trigger >**: open the Trigger menu | **Level**: the arrows set it while this menu is open, one converter step a press and faster while held (1/8 step in Average); press = 50% (the middle of the trigger source's signal) | **Readout**: Basic -> Levels -> Timing | — |
| **PRM** | **View**: Time -> FFT -> Split -> Waterfall -> X-Y | **< Back** | **< Back** | **< Back** |

FFT, Split and Waterfall views show **Window** (FFT window function) on SELECT,
**Trigger >** and **View**. X-Y shows **Trigger >** and **View**.

#### Hiding the softkeys

The bar and the measurement strip can get out of the way. Settings ->
Oscilloscope Settings -> **Softkeys** (experimental, 2026-12-18):

| Setting | What happens |
|---------|--------------|
| **Always** (default) | Bar and strip stay on screen |
| **Auto-hide** | The plot uses the full height. The first softkey press only brings up the bar; with it up, the keys do what it says |
| **Off** | The plot uses the full height. Softkeys act at the first press, and labels appear only while a menu is open |

In Auto-hide and Off, the bar and strip go away about 5 seconds after the last
key press, or when you leave a menu. The arrow keys keep what they adjust:
while it isn't V/div, a tag at the right of the selected channel's box in the
top bar says what it is (`Pos`, `Lvl`, `Tol` or `Cur`). **Arrows** moves it on,
and a channel key gives the arrows back to V/div.
In the time view they cover the bottom of the trace, which doesn't move or
change size. FFT, Split and X-Y shrink to make room. Waterfall always keeps the
bar. The setting survives a power cycle.

![The softkey bar appearing over a full-height trace](screenshots/scope-softkeys-autohide.gif)

### Channels

| Button | Action |
|--------|--------|
| **CH1 / CH2** | Channel off: turn it on, select it and open its menu. Channel on: select it and open its menu. Pressed again with its menu open: turn it off (if it was the trigger source, the trigger moves to the other channel) |

The selected channel is the one the arrows' V/div and its menu act on.
(Until 2026-12-15 CH1/CH2 cycled the coupling directly and there was no way to
turn a channel off.)

### Arrows

**Arrows** (MOVE) cycles what the arrow keys adjust; the softkey's value names
the stage and a popup confirms it:

| Stage | UP/DOWN | LEFT/RIGHT |
|-------|---------|------------|
| V/div (default) | V/div of the selected channel | Timebase |
| Trig lvl | Trigger level (the dotted line) | Timebase |
| Position | V/div | Trigger point across the screen. With our own FPGA design it keeps going off the screen: LEFT to look later than the trigger, RIGHT to look before it. The popup gives the time from the trigger to mid-screen |
| Mask tol (only while a mask exists) | Mask vertical tolerance ±2 counts | Mask horizontal tolerance ±1 sample |

While cursors are on they own the arrow keys (UP/DOWN move the active cursor,
LEFT/RIGHT switch cursor), the value reads **Cursors**, and pressing **Arrows**
turns them off and gives the arrows back to V/div.

### Other buttons

| Button | Action |
|--------|--------|
| **OK** | Toggle Run / Stop. In SINGLE after it has captured (**Done**): arm it again. While a mask failure is held: resume testing |
| **AUTO** | Time view: kept free for Autoset, which isn't there yet (it says so). It was the mask key until 2026-12-21; the mask is **Measure -> Mask**. FFT views: auto-configure the spectrum |
| **UP/DOWN** | FFT views: reference level ±5 dB |
| **LEFT/RIGHT** | FFT views: zoom the frequency range |

V/div and timebase labels are derived from bench measurements (`scope_cal.h`,
`scope_timebase.h`); a range or code with no measurement reads `--`, a
provisional one carries `~`. Since 2026-12-29 the V/div is a round 1-2-5 step
(each range's measured 32 counts, about 1.27x a step, rounded down to it) and
the trace is drawn at that step, so the grid can be read in volts
(Settings › Oscilloscope › Vertical). The time/div is a round step too
(200 ns to 50 ms): a division holds 25 samples, so the screen shows 250 of
each record's 1024 where it showed 320. The trigger position is counted in
samples (125 = centred), and a press moves it 16 of them, as before.

### Mask pass/fail (time view)

Teach a mask with **Measure -> Mask**: the next 8 good captures
become the mask. Press it again while teaching to cancel, or once a mask exists
to turn it off. A mask taught from the buttons starts at **Stop** (hold the
capture on a failure); one press on **Measure -> Mask** changes it to **On**
(keep testing through failures) and the next turns the mask off (until
2026-12-16 stop-on-fail had its own key). **AUTO** still goes straight from a
mask to off.
Tolerances are on **Arrows -> Mask tol**, and **OK** resumes after a held
failure.

Every capture is then judged PASS / FAIL, or skipped with a reason (for example,
a setting changed since teaching). Dotted lines show the mask. Columns that
broke it turn red, and a strip along the bottom shows the verdict. The right
half of the measurement strip's CH2 row shows `P<n> F<n>`, `MASK skip: <why>`,
or `FAIL ... HOLD-OK` while a failure is held. Full design: `docs/specs/scope/mask-pass-fail.md`.

The cursor readout shows delta-time (dt), frequency (1/dt), and delta-voltage (dV).

Note: Entering an FFT view claims the shared memory pool (88KB). Returning to time view releases it.

---

## Multimeter Mode

The four buttons directly under the screen are **softkeys**: the bar along the
bottom edge of the screen says what each one does, right above it, and its
current value. Softkeys arrived with the softkey UI (2026-10-06; spec
`docs/specs/platform/softkey-ui.md`).

### Softkeys

| Button | Big / Graph / Stats | Limits | Fuse |
|--------|---------------------|--------|------|
| **MOVE** | **Function**: next function | Function | **Cal leads**: hold the tips together and press, to take the lead offset off every reading. On the Types page: **Fuse type** |
| **SELECT** | **Reset**: min/max/avg, chart, histogram | **Low**: arrows move it; press again = set to the reading | **Rating** (next, wrapping; arrows step). In Scan: **Draw if >** presets 0.1 / 0.2 / 0.5 / 1 / 2 mV |
| **TRIGGER** | **Relative** on/off (zeros at the current reading). In Continuity: **Beep** threshold 10 / 30 / 50 / 100 Ohm | **High**, likewise | **Show**: Detail -> Table -> Scan -> Types |
| **PRM** | **View**: Big -> Graph -> Stats -> Limits -> Fuse | View | View |

### Other buttons

| Button | Action |
|--------|--------|
| **OK** | **Hold**: freeze the reading on screen now (HOLD badge); OK again = live |
| **LEFT / RIGHT** | Previous / next function (Fuse view: fuse type) |
| **UP / DOWN** | Limits view: move the highlighted limit. Fuse view: rating up/down (Scan: threshold ±0.1 mV) |
| **AUTO** | Automatic function select (DC V / AC V) |
| **SAVE** | Raw-frame debug overlay |

Changing function is instant: the reading shows dashes while the meter chip
switches in the background (~1.5 s in the `-meter` image). In the plain
`coldtrace` image only DC volts is measured; other functions show `---`.

### 11 Functions

```
0: DC Voltage       6: Resistance
1: AC Voltage       7: Continuity  (short = below the Beep threshold, default 30 Ohm)
2: DC Current (mA)  8: Diode Test
3: DC Current (A)   9: Capacitance
4: AC Current (mA) 10: Temperature
5: AC Current (A)
```

### 5 Views

- **Big** — the reading in 70 px digits, unit underneath, one line of min/max (or the relative reference, or SHORT/OPEN). Readable across the bench.
- **Graph** — compact reading, scrolling strip chart with an auto-scaled Y axis.
- **Stats** — min/max/avg/peak-to-peak and a histogram of the readings.
- **Limits** — pass/fail: a big PASS / FAIL box, the reading's position on a Low–High bar, pass and fail counts, and the last failing value. Entering it with a live reading sets Low/High to the reading ±5 %.
- **Fuse** — fuse current tester: probe the two metal tips on top of a fuse
  left in place, and it estimates the current from the voltage drop and the
  fuse's typical resistance (about ±10 %). Entering it switches to DC V.
  **Calibrate the leads first:** touch the probe tips together and press
  **Cal leads**. The meter reads about −1 mV with nothing connected, which
  would otherwise show as a ~120 mA draw on a 10 A fuse. The value is kept
  until power-off. No verdict is shown until the reading has been steady for
  about a second ("unsteady: probes on?", or WAIT in Scan).
  - **Detail**: a picture of the selected fuse, the current, a 0–150 mA bar
    with the 50 mA parasitic-draw mark, the drop and the fuse resistance.
  - **Table**: every rating of the type, largest at the top, with the current
    each would mean.
  - **Scan**: DRAW / NO DRAW against the threshold, for walking a fuse box
    with the engine off, plus the current if the fuse is 10/15/20/30 A
    (20/30/40/60 A for Maxi and J-Case).
  - **Types**: "which fuse is this?" — the five types to scale, front and top,
    and the common rating colours. The number on top of the fuse is what
    counts; colours vary.

---

## Signal Generator Mode

### Waveform & Output

| Button | Action |
|--------|--------|
| **SELECT** | Cycle waveform type |
| **OK** | Toggle output ON / OFF |

### Waveforms

```
Sine -> Square -> Triangle -> Sawtooth -> Full-Rect Sine -> Half-Rect Sine -> Pulse -> Noise
```

### Parameters

| Button | Action |
|--------|--------|
| **UP** | Increase amplitude (+0.1 Vpp) |
| **DOWN** | Decrease amplitude (-0.1 Vpp) |
| **LEFT** | Decrease duty cycle (-5%) |
| **RIGHT** | Increase duty cycle (+5%) |
| **PRM** | Cycle frequency presets: 1 -> 10 -> 100 -> 1k -> 10k -> 25k -> 1 Hz |

---

## Settings Mode

### Top-Level Menu

```
> Oscilloscope Settings    [sub-menu]
  Sound and Light
  Auto Shutdown            [Off / 5 / 10 / 15 / 30 / 60 min]
  Display Mode             [cycles theme]
  Math / Persist           [sub-menu]
  Component Tester         [sub-menu]
  Bode Plot                [sub-menu]
  Startup on Boot
  About                    [info screen]
  FPGA SPI Scanner
  Firmware Update          [USB HID bootloader]
  Factory Reset
```

### Navigation

| Button | Action |
|--------|--------|
| **UP** | Move selection up |
| **DOWN** | Move selection down |
| **OK** | Enter sub-menu or toggle selected option |
| **LEFT / RIGHT** | Change the value (Auto Shutdown, Display Mode, Startup on Boot) |
| **MENU** | Tap: back to the Settings list (from a sub-menu), then back to the instrument Settings was opened from. Hold: straight back to that instrument |

### Auto Shutdown (OK/LEFT/RIGHT to cycle)

```
Off -> 5 min -> 10 min -> 15 min -> 30 min -> 60 min -> Off
```

Default `30 min`. After that long without a key press the unit counts down
from 30 in a box (`Auto power-off`, `Press any key to stay on`) and then
powers off the same way as a POWER hold: `Goodbye!`, settings saved, then off
on battery, or the charge screen when USB power is attached. A key pressed
during the countdown only cancels it; it does not also do its usual job.
While USB is connected to a computer (enumerated) the timer is paused, so a
bench session never times out; unplugging starts a fresh interval. A USB
charger alone does not pause it, so on a charger the unit times out to the
charge screen.

### Display Mode (OK to cycle)

```
Dark Blue -> Classic Green -> High Contrast -> Night Red -> Dark Blue
```

### Startup on Boot (OK/LEFT/RIGHT to cycle)

```
Scope <-> Meter
```

The saved choice decides the first screen after power-on. With nothing
saved (a new or erased unit) the release image (`guest-coldtrace`) starts in
`Scope`, because its meter only does DC V; builds with the complete meter
(`guest-coldtrace-meter`, the plain build) start in `Meter`.

### Oscilloscope Settings Sub-menu (depth 1)

```
> Vertical          [Fixed / Autofit]
  CH1 20M Limit     [n/a]
  CH2 20M Limit     [n/a]
  Softkeys          [Always / Auto-hide / Off]
```

Press **OK** on any item to cycle its value. **MENU** to go back.

**Vertical.** *Fixed* (the default) draws each channel at the volts/div on its badge, a round 1-2-5 step from 10 mV to 10 V (×10 with a 10X probe), so a division on the grid is that many volts. A large DC offset can push the trace off its band, as on any scope at a fixed volts/div. *Autofit* stretches each trace to fill its band, so the shape is always visible but the grid no longer means volts. The choice is not saved: every boot starts on Fixed.

The 20M limit rows read `n/a`: no hardware path for the bandwidth limit is known (EXP-70). Coupling, probe, trigger mode and trigger edge were on this page until 2026-12-29 and now live only on the scope's softkeys, where they had always been: the **CH1** / **CH2** menu (Coupling, Probe) and the **Trigger** menu (Mode, Slope).

### Math / Persist Sub-menu (depth 3)

```
> Math Channel      [Off / A+B / A-B / A*B / A/B / Max / Min]
  Persistence       [On / Off]
  Back
```

- **Math Channel**: OK cycles through math operations, then back to Off
- **Persistence**: OK toggles on/off. Enabling persistence claims the shared memory pool (evicts FFT if active)

### Component Tester (depth 4)

| Button | Action |
|--------|--------|
| **SELECT** | Cycle component type |
| **OK** | Enter Resistor Calculator |

### Resistor Color Band Calculator (depth 5)

Interactive graphical resistor with 4 color bands (Digit 1, Digit 2, Multiplier, Tolerance).

| Button | Action |
|--------|--------|
| **LEFT/RIGHT** | Move between bands |
| **UP/DOWN** | Change selected band's color |
| **SELECT** | Simulate measurement and show pass/fail |
| **OK** | Back to Component Tester |

Calculates expected resistance from color bands, then compares against measured value showing deviation percentage and PASS/FAIL against the selected tolerance.

### About Screen (depth 2)

Shows device info, pool status, heap free, license. **MENU** or **OK** to go back.

---

## Quick Reference Card

```
+--------+------------------+------------------+------------------+------------------+
|  Key   |   Oscilloscope   |    Multimeter    |    Signal Gen    |     Settings     |
+--------+------------------+------------------+------------------+------------------+
| MENU   | -> Multimeter    | -> Signal Gen    | -> Scope         | Back             |
| (held) | -> Settings      | -> Settings      | -> Settings      | Back             |
| CH1    | Coupling DC/AC   |        -         |        -         |        -         |
| CH2    | Coupling DC/AC   |        -         |        -         |        -         |
| UP     | V/div up         |        -         | Amplitude up     | Selection up     |
| DOWN   | V/div down       |        -         | Amplitude down   | Selection down   |
| LEFT   | Timebase down    | Prev function    | Duty cycle down  |        -         |
| RIGHT  | Timebase up      | Next function    | Duty cycle up    |        -         |
| OK     | Run/Stop         | Hold             | Output on/off    | Enter / Toggle   |
| PRM    | Cycle FFT views  | Softkey: View    | Freq presets     |        -         |
| SELECT | Probe 1X/10X     | Softkey (Reset)  | Cycle waveform   | Cycle comp type  |
| MOVE   | Trigger edge     | Softkey (Func.)  |        -         |        -         |
| TRIGGER| Cursor mode      | Softkey (Rel.)   |        -         |        -         |
| AUTO   | FFT auto-config  | Auto function    |        -         |        -         |
| SAVE   | Screenshot       | Debug overlay    | Screenshot       | Screenshot       |
+--------+------------------+------------------+------------------+------------------+

Note: When cursors are active in Oscilloscope mode, UP/DOWN moves the cursor
and LEFT/RIGHT switches cursor selection (overrides V/div and timebase).
```
