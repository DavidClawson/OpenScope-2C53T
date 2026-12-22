# Test it yourself

You can run the same checks we run before a release. Nearly everything here has
been measured on one or two scopes with hobby-grade instruments, so a result from
another scope is useful, and one from better equipment than ours even more so.

Pick the level that matches what you own. Failures are as useful as passes.

## What you need

| Level | You need | What it checks |
|---|---|---|
| 1 | A 2C53T and a USB data cable | Remote control and the USB link |
| 2 | Also: a few known parts, and a multimeter you trust | The meter |
| 3 | Also: a signal generator and two BNC cables | Trigger, coupling, masks, steady display, volts and time |

Our own bench has a **JDS6600** two-channel generator (about 1 to 2 % in amplitude),
an AstroAI AM33D multimeter and resistor and capacitor kits. The level 3 scripts
drive the JDS6600 over USB. With any other generator, use the
[manual checks](#with-any-other-generator).

## Before you start

1. **Back up your calibration** if this is your first OpenScope flash. It can't be
   recovered later. See the [install guide](install.md#back-up-your-factory-calibration-first).
2. Flash the image the level asks for, from the
   [releases](https://github.com/DavidClawson/OpenScope-2C53T/releases):
   `coldtrace` starts in the scope, `coldtrace-meter` in the meter.
3. Get the scripts **from the same tag as your image**, and the host tool:

   ```bash
   git clone https://github.com/DavidClawson/OpenScope-2C53T.git
   cd OpenScope-2C53T
   git checkout <tag of the release you flashed>
   python3 -m venv .venv && . .venv/bin/activate
   pip install ./tools/openscope_host numpy
   openscope info
   ```

   `openscope info` prints the firmware version. If it does, you're ready.

Keep to low voltages: the scripts use a few volts at most. Never connect mains.

**Ports.** `openscope` and the level 1 script find the scope by themselves. The
other scripts expect Linux names, `/dev/ttyACM0` for the scope and `/dev/ttyUSB0`
for the generator. Elsewhere, pass yours (`--scope COM5 --jds COM6`;
`exp22_stability.py` calls them `--scope-port` and `--jds-port`). Our bench runs
Linux, so tell us if something fails on Windows or macOS.

## Level 1: only the scope

With the `coldtrace` image:

```bash
python3 scripts/bench_remote_state.py
```

It changes settings over USB, reads each one back, and puts them back afterwards.
Leave the buttons alone while it runs. Each line says `PASS` or `FAIL`, and the last
line is the score. The script comes with
[#148](https://github.com/DavidClawson/OpenScope-2C53T/pull/148), so until that is
merged you need its [experimental
release](https://github.com/DavidClawson/OpenScope-2C53T/releases/tag/v0.6.0-exp.148).

## Level 2: the meter

With the `coldtrace-meter` image, connect one part at a time:

```bash
python3 scripts/meter_kit_bench.py res 1000 --tol 5 --label "1k 5%"
python3 scripts/meter_kit_bench.py cap 100e-9 --tol 20 --label "104 ceramic"
python3 scripts/meter_kit_bench.py diode 0.6 --tol 25 --label "1N4148"
python3 scripts/meter_kit_bench.py dcv 1.5 --tol 20 --label "AA cell"
python3 scripts/meter_kit_bench.py summary
```

If you have a good multimeter, measure the part with it first and give **that**
number instead of the printed value, with a smaller `--tol`. Put the multimeter's
model in the label.

## Level 3: a signal generator

### With a JDS6600

Connect its CH1 to the scope's CH1 and CH2 to CH2. With the `coldtrace` image:

```bash
python3 scripts/bench_regression.py               # everything, about 30 minutes
python3 scripts/bench_regression.py --only mask   # or one: trigger, mask, coupling
```

Each suite prints its own result, and the logs go to
`reverse_engineering/captures/regression/`. The pass limits are written at the top
of each script and were fixed before the first run.

The `ownfpga-coldtrace` image has its own scripts: `speed_bench.py`,
`auto_bench.py`, `avg_bench.py`, `trig_pos_bench.py` and `trig_level_bench.py`.

### With any other generator

Set the generator by hand and compare what it says with what the scope says. Let it
warm up first, and set its output for a high-impedance load, or the scope will read
twice the voltage on the generator's display.

| Check | Signal | On the scope | Write down |
|---|---|---|---|
| Time | Sine, 2 V peak to peak, 100 Hz to 100 kHz | A time/div that shows 5 to 20 cycles | Set frequency, and the Freq reading |
| Volts | 100 Hz sine | Each volts/div, signal filling about half the screen | Vrms, and AC volts from a good multimeter on the same signal |
| Coupling | 200 Hz sine, 0.5 V peak to peak; step the offset from 0 to 1 V | DC, then AC | Whether the trace moves in DC and stays in AC |
| Trigger | 1 kHz sine, then square | Normal; rising, then falling edge; level above the signal | Whether it holds still, and stops when the level misses |
| Bandwidth | Sine, constant amplitude, rising frequency | One volts/div, both channels | Vpp at each frequency, and the cable and termination |

These save what the scope saw, so we can check it later:

```bash
openscope scope --channels 1,2 --frames 3 --out sine_1khz.csv
openscope screenshot sine_1khz.png
```

To run the scripts with your generator, it needs a small Python class with the same
methods as `JDS6600` in [`scripts/bench.py`](../scripts/bench.py): `output`,
`waveform`, `freq`, `amp`, `offset`, `duty` and `phase`.
[#51](https://github.com/DavidClawson/OpenScope-2C53T/pull/51) is working on
letting scripts choose a generator. A driver for yours would be welcome.

## If your equipment is better than ours

These are the numbers our own instruments can't settle:

- **Volts.** The scale rests on hobby generators and multimeters. The two largest
  volts/div settings are still marked `~`, and the four smallest come from a single
  scope. A calibrated source or a bench multimeter would settle both.
- **Bandwidth.** We measured up to 59 MHz
  ([EXP-101](experiments/2026-12-19-101-input-bandwidth.md)), but the result is no
  better than our generator's own flatness. A levelled generator would tell the two
  apart.
- **Meter current.** We have no check of the current ranges.

## Reporting

Comment on the pull request or release you tested, or open an
[issue](https://github.com/DavidClawson/OpenScope-2C53T/issues/new/choose), with:

- the release tag and image name, and the output of `openscope info`
- your board revision, if you know it ([how to tell](board_revisions.md))
- the instruments you used, and when they were last calibrated if you know
- the script's **whole** output, not only the failures
- anything you did differently

If a check fails, run it once more and report both runs.
