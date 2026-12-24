# Spec: alternator ripple

**Track:** modules
**Stage now:** S0 (a sketch: runs in the simulator, never on hardware)
**Champion:**

## What it is

Settings > Alternator Ripple. Clip CH1 to the car battery, start the engine, and the screen
says whether the alternator's ripple looks normal, a bit high, high, or uneven, with the
ripple in mV RMS, its frequency and its trace. OK holds the reading. The scope's own
settings come back when the page closes.

It doesn't measure the charging voltage. On a range that shows 14 V, one ADC count is
about as large as a healthy alternator's whole ripple, so the page uses AC coupling and a
sensitive range. Read the charging voltage with the meter.

## Prior art

Meters: Fluke describes the test on the AC volts range, with [50 mV or less desirable and
0.30 to 0.50 V as the fault range](https://www.fluke.com/en-us/learn/blog/digital-multimeters/how-to-test-alternator-ripple-voltage-with-a-multimeter);
the [Fluke 88 V manual](https://manualslib.com/manual/786314/Fluke-88-V.html?page=52) puts the
limit at 0.5 V. Scopes are preferred because [the shape says more than the
size](https://ricksfreeautorepairadvice.com/alternator-ac-ripple-test/). Stock has no such screen.

## Our angle

It shows the size and the shape together, and says what it can't tell:

- **Size** is RMS, because the published limits are meter readings.
- **Shape** is the share of the ripple's power in its strongest line ("purity"). Six good
  diodes give six equal pulses a turn: 0.81 or more in the model. With one diode open the
  pattern repeats once a turn: 0.66 or less. The limit is 0.75.
- **A whole phase missing gives large pulses that are all alike**, so only the size tells.
  A test pins this down.
- With heavy smoothing (an 800 Hz low-pass in the model) the shape is wrong in about a
  quarter of cases. Whether a real battery and wiring smooth that much isn't known.
- 25 kS/s sees ripple up to 12 kHz. Six pulses at 1000 electrical turns a second is 6 kHz.

The analysis (`firmware/src/modules/alternator_test.c`) takes samples and a scale and knows
nothing about this device, so it fits any ADC. `scope_loan.c` is the other reusable part: it
lends the scope to a screen and gives it back.

## Hardware dependencies

- The gain table (EXP-08/09/21) for mV; the 25 kS/s rate (EXP-74).
- The coldtrace image. Its acquisition task runs in every mode; other builds only capture in
  scope mode, and the page stays at "Reading...".
- CH1's AC coupling relay (PD12). Its corner is about 9 Hz.

## Known gaps

- A mask test left running keeps testing the page's records, and a held failure stops them.
- The bottom bar still says "MENU/SELECT to navigate".
- The simulator's translation list has the page's title but not its verdicts, which only
  appear with an alternator signal.

## Stage ladder

| To reach | Criterion (checkable) |
|---|---|
| S1 | Bench tests 1 to 5 below pass on unit #1, written up in `docs/experiments/` |
| S2 | Test 6 on a running car: the RMS agrees with a meter on AC volts within 20%, and the verdict is "normal" or "a bit high" on a car with no charging fault |
| S3 | A car with a known bad diode reads "uneven", and three cars without one don't |

## Bench tests

Write down each expected result before the run. Image: `guest-coldtrace` from this branch.

| # | Test | Passes if | Would show |
|---|---|---|---|
| 1 | `scripts/alternator_bench.py`: 1200 Hz sine, 0.06 to 3 Vpp | RMS within 8%, frequency within 1%, right verdict at each of six sizes | wrong gain, range steps that don't settle |
| 2 | same run: +5 V DC on the sine; generator off | RMS moves under 5%; "no ripple" | coupling relay not switched; noise judged as ripple |
| 3 | `--two-tone`, two 1 k resistors | purity within 0.05 of 1.00, 0.92 and 0.55; only the last "uneven" | the shape test on real records |
| 4 | same run as 1: the sine on a stored record before opening and after closing. By hand: leave by MENU, by `mode scope`, by switching off, then start again | the record's size, position and period are unchanged; after the restart the range, coupling and timebase are the user's | a loan that isn't returned, or saved |
| 5 | A 12 V battery clipped on and off with the page open, ten times | "no ripple" again within 5 s each time; test 1 still passes after | trouble from a 12 V step on a sensitive range |
| 6 | A car: engine off, idle, 2000 rpm, 2000 rpm with lights and fan; a meter on AC volts beside it | see S2. Save each record (`spi3 frame`) | what real ripple looks like |

Test 5 comes before test 6, and starts on a small 9 V battery. Use a 1X lead with its ground
clip on the battery's negative post, clear of belts and the fan. The unit runs on its own
battery, not on USB, so nothing links the car to a computer.
