# Reference measurements of one 2C53T under stock V1.2.0

What one retail 2C53T did under FNIRSI's stock V1.2.0 with a bench multimeter beside it:
the generator's output, the multimeter in DC and AC volts, the meter's inputs, the two
oscilloscope channels on one signal, and two RC low-passes. Collected here from
[#122](https://github.com/DavidClawson/OpenScope-2C53T/issues/122) so that the README's
"Signal generator" and "Bode plot" rows, and tests, have something measured to point at.

**Nothing on this page was measured under OpenScope.** It is one unit, one reference
meter and, unless a row says otherwise, one run.

## How these were taken

- **The unit.** One retail 2C53T running stock V1.2.0 with the USB link patch of
  [Metalaria/fnirsi-2c53t-link][repo]. The readings are stock's own: the link sends out
  each frame of the meter chip with stock's meter state, and the oscilloscope's records as
  stock holds them.
- **The generator.** Stock's own waveforms, set with the instrument's keys, except where a
  row says "USB Wave": there a table of 100 samples had been written over USB and stock
  played it as the entry the patch adds to its list.
- **The reference.** A Brymen BM869s read through its BU-86X cable, its packets logged
  between the 2C53T's frames. "1 kΩ" below is one resistor, 0.9959 kΩ by the Brymen.
- **The logs.** Every figure is from a log kept in that repository, linked from each
  section at commit `d1f72bf`, with the write-up it was first given in. That repository's
  tests hold the write-ups' figures against the logs; "Recomputing" at the end has the
  commands.

## Signal generator

### Output level

| Setting | Measured by the Brymen | Log |
|---|---|---|
| Sine Wave, 50 Hz, 3.0 V; leads on the generator's clips, nothing else connected | 1.0527 V AC | [rms][s-rms] |
| "USB Wave", 3.0 V, flat tables at 61 levels | DC: 0.8010 mV for each count of the table and -0.73 mV at none; no level further than 0.27 mV from that line. 0.0151 V at the lowest table value (20), 2.9948 V at the highest (3740) | [sweep][s-sweep], `dc.txt` |
| "USB Wave", 3.0 V, a full-scale sine at 50 Hz | 0.8002 mV for a count of the table's RMS | [sweep][s-sweep] |
| "Direct current" (the tenth entry of stock's list) at 2.5 V | 2.499 V with nothing drawn, from the two loads of the next table | [curve][s-curve], `brymen_dc.txt` |

A sine of 3.0 V peak to peak is 1.061 V RMS.

### Output impedance: 52 Ω

"Direct current" at 2.5 V feeding a part through the 1 kΩ resistor, the Brymen in DC
volts on each end of the resistor, six packets each ([curve][s-curve], `brymen_dc.txt`):

| The part | At the generator's side | Across the part | Current drawn |
|---|---|---|---|
| an LED | 2.4652 V | 1.8097 V | 0.6582 mA |
| a 1N4148 | 2.4072 V | 0.6399 V | 1.7746 mA |
| a 1N4007 | 2.4072 V | 0.6324 V | 1.7821 mA |

The output is 58.0 mV lower for the 1.12 mA more that the diodes draw than the LED: 52 Ω
(52.0 with the 1N4148's current, 51.6 with the 1N4007's). Two loads and one setting; the
output was not measured with nothing connected, nor at another amplitude, nor with a
waveform.

### The amplitude setting

A sine of 120 Hz, the Brymen in DC volts on the clips (it reads the output's mean), the
amplitude changed by stock's own up and down keys, ordered over USB
([amplitude][s-amplitude]). The last column is the first reading scaled by the mean of the table that stock's routine builds
at each amplitude, that routine run in emulation.

| Amplitude set | The output's mean | From stock's table |
|---|---|---|
| 3.0 V | 1.5066 V | (reference) |
| 2.0 V | 1.0092 and 1.0093 V | 1.0096 V |
| 1.5 V | 0.7605 V | 0.7611 V |
| 0.1 V | 0.0643 V | 0.0653 V |

Back at 3.0 V the three readings were 1.1126, 1.2915 and 1.2527 V. Later the same morning
the same step from 1.5 V read 1.5053 V from 0.2 s after it, twenty-five readings alike.
What the three were is not known.

### Frequency

| Set to | Played | How it was read | Log |
|---|---|---|---|
| 20 Hz, 50 Hz, 400 Hz, 1 kHz | 20.00 Hz, 50.00 Hz, 400.0 Hz, 1.000 kHz | the Brymen's counter, in AC volts | [acv pairs][s-acv] |
| 2 Hz, 3 Hz, 5 Hz | 1.9999, 2.9998, 5.0001 Hz | the fundamental fitted to one oscilloscope record each, 20 ms per division | [low frequency][s-low] |
| 1 Hz | 2.2020 to 2.2045 Hz, 2.2035 on average | the same, 24 records | [low frequency][s-low] |

**The 1 Hz setting plays 2.2 Hz.** Stock's routine stores a divider of 119999 in a
register of 16 bits, which keeps 54463, with the timer's clock at 240 MHz and its period
at 20: 2.2033 Hz ([notes on stock][d-notes], "Signal generator"). With the link
repository's `--generator-1hz` option, which changes that routine, the same setting plays
1.00005 and 1.00002 Hz, fitted to two logs of the Brymen ([patch 7][s-patch7]).

That clock was checked at fifteen more dividers, written over USB: from 20 Hz to 10 kHz
the Brymen's counter showed the frequency the divider's arithmetic gives to its four
digits, or one count under it ([results of 2026-12-02][d-1202]).

### The five waveforms and their RMS

Stock's first five waveforms at 50 Hz and 3.0 V. The table each one plays was read back
over USB, and the Brymen was on the clips with nothing else connected ([rms][s-rms]).

| Waveform | Table's RMS over the sine's | Brymen, AC volts | over its sine reading | against the table |
|---|---|---|---|---|
| Sine Wave | 1.0000 | 1.0527 V | 1.0000 | |
| Square Wave, 50 % | 1.4143 | 1.4893 to 1.4894 V | 1.4148 | +0.04 % |
| Sawtooth wave, 50 % (a triangle) | 0.8169 | 0.8598 V | 0.8168 | -0.01 % |
| Half-wave | 0.5452 | 0.5735 V | 0.5448 | -0.08 % |
| Full Wave | 0.4354 | 0.4573 V | 0.4344 | -0.22 % |

## Multimeter: DC volts

### Along a staircase, 0 to 5 V

An Arduino Mega 2560 gave 17 levels from 0 to its supply through the 1 kΩ resistor and
100 µF, 8 s each, up and down, for 300 s; stock in DC voltage and the Brymen in DC volts
on the same two points. The first 2 s and the last 1.5 s of each level are left out
([staircase][s-staircase]).

| Stock's display | Levels | Brymen's readings | Stock against the Brymen | Mean |
|---|---|---|---|---|
| three decimals (`4.972 V`) | 21 | 1.8680 to 4.9727 V | -0.050 to -0.001 % | -0.025 % |
| four decimals (`1.5568 V`) | 11 | 0.3112 to 1.8676 V | +0.015 to +0.108 % | +0.058 % |

- At zero: stock 0.0007 V, the Brymen 0.65 mV.
- Stock sent 6.05 meter frames a second.
- Both meters were still moving 1 to 2 mV for 3 to 4 s after each step of the staircase.
  With the generator's flat tables as the source, no capacitor and no Arduino, neither
  meter is further than 0.1 mV from where it ends 1 s after a step ([sweep][s-sweep]): the
  tail was the staircase's.

### Where the display changes range

| Source | Going up | Coming down |
|---|---|---|
| The staircase | between 1.869 and 2.178 V | between 1.557 and 1.868 V |
| The generator's flat tables, 1.5 to 2.2 V and back in steps of 20 mV ([sweep][s-sweep], `dc_range.txt`) | four decimals at 1.9830 V, three at 2.002 V | three decimals at 1.801 V, four at 1.7831 V |

Between those voltages the same input is read on either range, depending on where it
came from, and the two ranges are not on the same side of the Brymen: +0.055 to +0.067 %
over it on four decimals (38 steps) and -0.053 to +0.006 % on three (31 steps) in the
sweep. One level of the staircase, 1.87 V, was read both ways: 1.868 V with the Brymen at
1.86803 V coming down, 1.8688 V with the Brymen at 1.86763 V going up.

### Single points

| Circuit | Stock | Brymen | Log |
|---|---|---|---|
| An Arduino's 5 V pin, both meters across it | DC V: 5.054 V in 56 frames, 5.053 V in 4 | 5.0552 to 5.0554 V in 10 packets | [two meters][s-two] |
| The same pin through the 1 kΩ resistor, both meters in series, mA inputs | DC mA: 5.036 to 5.038 mA in 120 frames | 5.050 and 5.051 mA in 21 packets | [two meters][s-two] |

## Multimeter: AC volts

### It measures the RMS

The five waveforms again, on a breadboard, stock's meter right after the Brymen on the
same two rows. Something else was connected across the generator there (the sine read
1.0090 V, not the 1.0527 V of the clips) and what it was was not noted; both meters
measured that same signal ([rms][s-rms]).

| Waveform | Brymen | Stock, 19 frames each | Stock against the Brymen | Frequency in stock's frames | Brymen's counter |
|---|---|---|---|---|---|
| Sine Wave | 1.0090 to 1.0091 V | 1.0085 V | -0.05 % | 50 | 49.99, 50.00 Hz |
| Square Wave | 1.4312 V | 1.4259 V | -0.37 % | 50 | 50.00 Hz |
| Sawtooth wave | 0.8224 V | 0.8221 V | -0.04 % | 0 | 50.00 Hz |
| Half-wave | 0.5456 to 0.5457 V | 0.5458 V | +0.03 % | 0 | 49.99, 50.00 Hz |
| Full Wave | 0.4351 V | 0.4357 V | +0.14 % | 0 | 49.99 Hz |

Stock is within 0.4 % of the Brymen on all five, and the Brymen follows the tables' RMS
within 0.22 % (the table above). A meter that averaged would be 11 % high on the square
and 4 % low on the triangle.

### By frequency

Stock's own sine at 3.0 V through the 1 kΩ resistor, both meters between its other end
and the generator's ground, 120 frames at each setting ([acv pairs][s-acv]):

| Generator | Stock | Brymen | Stock against the Brymen |
|---|---|---|---|
| 20 Hz | 1.0373 to 1.0375 V | 1.0486 and 1.0487 V | 1.06 to 1.09 % lower |
| 50 Hz | 1.0513 to 1.0517 V | 1.0517 to 1.0521 V | from the same to 0.08 % lower |
| 400 Hz | 1.0531 V | 1.0526 and 1.0527 V | 0.04 to 0.05 % higher |
| 1 kHz | 1.0468 to 1.0470 V | 1.0522 and 1.0523 V | 0.49 to 0.52 % lower |

A full-scale sine ("USB Wave", 100 steps a period) at 15 frequencies, each set over USB,
8 s each, both meters on the clips ([patch 7][s-patch7], `frequency.txt`). Stock over the
Brymen, against that ratio at 20 Hz:

| 31 Hz | 49 Hz | 76 Hz | 118 Hz | 184 Hz | 287 Hz | 447 Hz | 697 Hz | 1087 Hz | 1694 Hz | 2640 Hz | 4116 Hz | 6415 Hz | 10000 Hz |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| +0.72 % | +1.03 % | +1.14 % | +1.19 % | +1.19 % | +1.17 % | +1.10 % | +0.93 % | +0.45 % | -1.14 % | -7.59 % | -31.88 % | -72.33 % | -95.04 % |

Against the Brymen itself stock is 1.06 % low at 20 Hz, within 0.14 % from 49 to 697 Hz,
2.19 % low at 1694 Hz and 8.57 % low at 2640 Hz. It crosses 70.7 % between 2640 and
4116 Hz: 3898 Hz on a straight line in logarithmic axes. The Brymen's own reading moves
0.44 % over the sweep. One sweep, one amplitude.

The same from tables instead of the timer: a full-scale sine of 1, 2, 3, 4, 5, 7 and 10
periods in the 100 samples with the generator at 1 kHz ([sweep][s-sweep],
`tones_1khz.txt`):

| Tone | 1 kHz | 2 kHz | 3 kHz | 4 kHz | 5 kHz | 7 kHz | 10 kHz |
|---|---|---|---|---|---|---|---|
| Stock against the Brymen | -0.51 % | -3.67 % | -12.96 % | -30.30 % | -50.55 % | -79.06 % | -95.16 % |
| Brymen against the table's RMS | (reference) | -0.10 % | -0.19 % | -0.26 % | -0.35 % | -0.43 % | -0.67 % |

3 dB down at 3.9 kHz here too. The fall is not that of a single pole: 5 % is left at
10 kHz, where the single pole at 5.25 kHz first fitted to the pulses below would leave
46 %.

### By amplitude

A 50 Hz sine ("USB Wave") from 0.105 to 1.052 V, 20 s a step, up and back
([sweep][s-sweep], `amplitude_20s.txt`). Stock stays within -0.12 to +0.01 % of the
table's RMS at the 16 steps in which its lead held:

| Sine | 1.05 V | 0.84 V | 0.63 V | 0.42 V | 0.32 V | 0.21 V | 0.105 V |
|---|---|---|---|---|---|---|---|
| Stock, against the table | (reference) | -0.00 % | -0.03 % | -0.03 % | -0.05 % | -0.08 % | -0.12 % |
| Brymen, against the table | (reference) | -0.04 % | -0.12 % | -0.26 % | -0.42 % | -0.60 % | -1.02 % |

The Brymen was on its 5 V range throughout; the two lowest steps are under 5 % of it.

### Pulses of one RMS

A sine of 0.296 V at 50 Hz, then pulses of 50, 20, 10, 5, 3, 2 and 1 samples of the
hundred with the height that keeps that RMS ([sweep][s-sweep], `crest.txt`):

| Table | 50 | 20 | 10 | 5 | 3 | 2 | 1 |
|---|---|---|---|---|---|---|---|
| Crest factor | 1.00 | 2.00 | 3.00 | 4.36 | 5.69 | 7.00 | 9.95 |
| Stock, against its sine | -0.26 % | -0.33 % | -0.68 % | -1.48 % | -2.50 % | -3.85 % | -7.92 % |
| Brymen, against its sine | -0.05 % | +0.21 % | +0.30 % | +0.27 % | +0.20 % | +0.10 % | -0.32 % |
| Each pulse's spectrum through the response by frequency above | -0.29 % | -0.46 % | -0.84 % | -1.61 % | -2.64 % | -4.01 % | -8.19 % |

No measured figure is more than 0.27 of a point from the last row, so up to a crest
factor of 9.95 stock's fall is its response by frequency.

### When stock's frames carry a frequency

Bytes 10 and 11 of the meter chip's frame are the frequency stock shows beside an AC
voltage. They are zero with a signal present in these cases:

- In 69 settled AC-volt readings (the sweeps of 2026-12-02, the five waveforms, the four
  frequencies) stock shows 0 Hz at each of the 50 in which it
  reads 0.9473 V or less, and a frequency at each of the 19 in which it reads 1.0085 V or
  more. Where between those it changes has not been looked for.
- A 50 Hz sine shows 0 Hz at 10 to 90 % of the full scale and 50 Hz only at 100 %; the
  Brymen's counter shows 50.00 Hz from 30 % up.
- The triangle, the half-wave and the full wave of the table above (0.82, 0.55 and 0.44 V)
  show 0 Hz in all 57 frames, with a signal the Brymen counts at 50 Hz.
- In the sweep of 15 frequencies stock shows the frequency up to 1694 Hz (as 1696) and 0
  from 2640 Hz up, where it reads under 1 V; that sweep does not say whether it stops at
  a frequency or at a voltage.
- In AC current, 1 mA at 50 Hz on either input, bytes 10 and 11 are zero in all 240
  frames ([two meters][s-two]).

`firmware/tests/fixtures/meter_stock_frames.h` already holds 64 AC-volt frames from these
logs with stock's reading of each: 28 with 45 to 65 in those bytes, 24 with another value
and 12 with zero. `tests/test_meter_stock_corpus.c` records that `main` gives no reading
for those 36, nor for 13 of the 28, which have the display's leading 1 lit (#86, PR #97).

## The meter's inputs

With the meters' leads joined and nothing else ([inputs][s-inputs]):

| Stock in | How | Result |
|---|---|---|
| AC voltage | the Brymen in ohms across stock's input | 11.0 to 11.3 MΩ in 86 of 102 readings, median 11.14 MΩ |
| DC voltage | the Brymen in ohms across stock's input | no steady value: 17.7 to 50.0 MΩ, and over range in 30 packets of 102 |
| DC voltage | both meters in DC volts, in series across the generator's DC output, 0.5 to 2.9 V in seven levels | each shows half: stock's mean over the Brymen's is 0.991 to 1.014 |

The Brymen's [manual](https://www.manualslib.com/manual/1367679/Brymen-Bm867s.html?page=19) gives its DC input as 10 MΩ. No reading of the series log stays
still: with both meters turned to AC volts on the same circuit they show 0.6 to 3.2 V at
50 Hz.

## Oscilloscope: the two channels on one signal

Both probes on one point of the generator's output, both channels in DC, X1 and 1 V per
division, the generator playing seven tones at once from a table written over USB. Each
tone is fitted by least squares in both records of a pair; the figure is CH2's amplitude
over CH1's ([how][d-response]).

| Capture | Tones | CH2 over CH1: the tones' means over six pairs, lowest to highest | Phase, the same |
|---|---|---|---|
| 2 ms per division, tones 1, 2, 3, 5, 8, 13 and 21 times 100 Hz ([response][s-response], `same_signal/`) | 100 Hz to 2.1 kHz | 0.975 to 1.018 | -0.7° to +1.2° |
| 20 ms per division, the same tones times 2.2 Hz ([low frequency][s-low], `sum_tones_same/`) | 2.2 to 46 Hz | 0.974 to 1.015 | -1.0° to +1.3° |
| 20 ms per division, tones 1, 3, 5, 7, 11, 15 and 21 times 2.2 Hz ([low frequency][s-low], `odd_tones_same/`) | 2.2 to 46 Hz | 0.990 to 1.001 | -0.30° to +0.33° |

By tone, the first capture:

| Tone | CH2 over CH1, mean | lowest to highest | Phase, mean |
|---|---|---|---|
| 100 Hz | 0.990 | 0.981 to 0.999 | +0.2° |
| 200 Hz | 0.998 | 0.994 to 1.004 | +0.4° |
| 300 Hz | 0.975 | 0.970 to 0.979 | +0.4° |
| 500 Hz | 1.011 | 1.002 to 1.025 | -0.3° |
| 800 Hz | 0.997 | 0.993 to 1.002 | +0.8° |
| 1300 Hz | 1.018 | 1.014 to 1.022 | +1.2° |
| 2100 Hz | 0.999 | 0.993 to 1.009 | -0.7° |

- With the first set of tones the ratio is lowest at the third tone and highest at the
  sixth, at 100 Hz and at 2.2 Hz alike: the same places in the set, at frequencies 45
  times apart. Sums and differences of those tones fall on other tones of the set; of odd
  tones they fall between them. With odd tones the two channels agree within 1 % and
  0.33°.
- Not established: where between the generator and the samples those products are made.
- In the first CH1 record the tones up to 800 Hz are within 1.5 % of what was sent,
  taking the record's span for the table's; 1300 Hz is 4 % lower and 2100 Hz 8 % lower,
  on both channels alike.
- At 1 V per division a count is 40 mV.

## Two RC low-passes

CH1 on the generator's side of the 1 kΩ resistor (995.9 Ω), CH2 on its other end, from
where a capacitor goes to ground; six pairs of records each, divided by the capture of
the same signal on both channels. The capacitors were measured out of the circuit by the
Brymen.

### 995.9 Ω and a ceramic capacitor of 63.6 nF

Marked 104; 63.5 to 63.7 nF on the Brymen. Tones 1, 2, 3, 5, 8, 13 and 21 times 100 Hz,
2 ms per division ([response][s-response], `rc_1k_104/`).

| Tone | Gain | lowest to highest | Phase | An ideal 63.6 nF with 995.9 Ω |
|---|---|---|---|---|
| 100 Hz | 0.992 | 0.987 to 1.000 | -2.7° | 0.999, -2.3° |
| 200 Hz | 0.986 | 0.978 to 0.995 | -4.2° | 0.997, -4.6° |
| 300 Hz | 0.978 | 0.976 to 0.985 | -6.8° | 0.993, -6.8° |
| 500 Hz | 0.960 | 0.954 to 0.965 | -10.4° | 0.981, -11.3° |
| 800 Hz | 0.939 | 0.936 to 0.942 | -15.9° | 0.953, -17.7° |
| 1300 Hz | 0.876 | 0.870 to 0.885 | -24.9° | 0.888, -27.4° |
| 2100 Hz | 0.764 | 0.762 to 0.771 | -34.7° | 0.767, -39.9° |

The gain is within 0.022 of the ideal at every tone. The phase is within 0.4° up to
300 Hz and lags less than the ideal from 500 Hz up, by 5.2° at 2100 Hz. Fitted as an
ideal capacitor: 58.3 nF. One capacitor, one capture, taken with the first set of tones;
the load of the probe and of the channel's input on the junction is not taken out.

### 995.9 Ω and an electrolytic capacitor of 105 µF

Marked 100 µF; 104.9 and 105.0 µF on the Brymen. Odd tones, the generator set to 1 Hz
(2.2 Hz played), 20 ms per division ([low frequency][s-low], `odd_tones_rc/`).

| Tone | Gain | lowest to highest | Phase | An ideal 104.95 µF with 995.9 Ω |
|---|---|---|---|---|
| 2.20 Hz | 0.564 | 0.560 to 0.566 | -54.6° | 0.568, -55.4° |
| 6.61 Hz | 0.220 | 0.219 to 0.221 | -70.0° | 0.224, -77.0° |
| 11.02 Hz | 0.128 | 0.124 to 0.131 | -81.9° | 0.137, -82.1° |
| 15.43 Hz | 0.105 | 0.100 to 0.108 | -76.7° | 0.098, -84.4° |
| 24.24 Hz | 0.077 | 0.073 to 0.081 | -85.9° | 0.063, -86.4° |
| 33.05 Hz | 0.045 | 0.043 to 0.047 | -89.6° | 0.046, -87.4° |
| 46.28 Hz | 0.033 | 0.030 to 0.035 | -78.9° | 0.033, -88.1° |

The gain is within 0.014 of the ideal at every tone: 1 % of it at 2.2 Hz and 23 % at
24 Hz. Fitted as an ideal capacitor: 104.8 µF. All the tones but the first are 15 to
106 mV across the capacitor, on a channel whose count is 40 mV; CH2 at a finer scale was
not tried.

## Not measured

- Anything under OpenScope.
- The generator's output impedance at more than the one setting, and its output with
  nothing connected.
- Where between 0.947 and 1.009 V stock starts to show a frequency.
- The two channels against each other at time bases other than 2 and 20 ms per division,
  at scales other than 1 V per division, with the generator at an amplitude other than
  3.0 V, or above 2.1 kHz.
- A second unit, and a second reference meter.

This page has no DC voltage above 5.1 V, and no AC voltage above 1.5 V with the Brymen on
it.

## Recomputing

In a clone of [Metalaria/fnirsi-2c53t-link][repo] at `d1f72bf`, with Python 3 and no
device:

```bash
python3 fnlink.py steps sessions/2026-12-01_staircase/staircase.txt
python3 fnlink.py sweep-read sessions/2026-12-02_sweep/tones_1khz.txt
python3 fnlink.py sweep-read sessions/2026-12-02_sweep/crest.txt
python3 fnlink.py sweep-read sessions/2026-12-02_patch7_unit/frequency.txt
python3 fnlink.py response sessions/2026-12-01_low_frequency/odd_tones_rc --f0 2.2035 \
    --base sessions/2026-12-01_low_frequency/odd_tones_same --lowpass 995.9
python3 test/test_bu86x.py && python3 test/test_steps.py && python3 test/test_sweep.py
python3 test/test_shapes.py && python3 test/test_inputs.py && python3 test/test_response.py
```

The write-ups these figures were first given in:
[results from 2026-11-25 on][d-1125] (the two meters, AC voltage, the staircase, the
sweeps, the inputs), [results of 2026-12-02][d-1202] (the frequency over USB, the 1 Hz
setting), [results of 2026-12-09][d-1209] (the amplitude), [the response of a circuit from
one capture][d-response] (the channels, the low-passes, the 1 Hz setting).

[repo]: https://github.com/Metalaria/fnirsi-2c53t-link
[s-acv]: https://github.com/Metalaria/fnirsi-2c53t-link/tree/d1f72bfa0fc1ed9080e0f5291f1469694d4a87c1/sessions/2026-11-30_acv_pairs
[s-two]: https://github.com/Metalaria/fnirsi-2c53t-link/tree/d1f72bfa0fc1ed9080e0f5291f1469694d4a87c1/sessions/2026-11-30_two_meters
[s-curve]: https://github.com/Metalaria/fnirsi-2c53t-link/tree/d1f72bfa0fc1ed9080e0f5291f1469694d4a87c1/sessions/2026-12-01_curve
[s-low]: https://github.com/Metalaria/fnirsi-2c53t-link/tree/d1f72bfa0fc1ed9080e0f5291f1469694d4a87c1/sessions/2026-12-01_low_frequency
[s-response]: https://github.com/Metalaria/fnirsi-2c53t-link/tree/d1f72bfa0fc1ed9080e0f5291f1469694d4a87c1/sessions/2026-12-01_response
[s-rms]: https://github.com/Metalaria/fnirsi-2c53t-link/tree/d1f72bfa0fc1ed9080e0f5291f1469694d4a87c1/sessions/2026-12-01_rms
[s-staircase]: https://github.com/Metalaria/fnirsi-2c53t-link/tree/d1f72bfa0fc1ed9080e0f5291f1469694d4a87c1/sessions/2026-12-01_staircase
[s-inputs]: https://github.com/Metalaria/fnirsi-2c53t-link/tree/d1f72bfa0fc1ed9080e0f5291f1469694d4a87c1/sessions/2026-12-02_inputs
[s-sweep]: https://github.com/Metalaria/fnirsi-2c53t-link/tree/d1f72bfa0fc1ed9080e0f5291f1469694d4a87c1/sessions/2026-12-02_sweep
[s-patch7]: https://github.com/Metalaria/fnirsi-2c53t-link/tree/d1f72bfa0fc1ed9080e0f5291f1469694d4a87c1/sessions/2026-12-02_patch7_unit
[s-amplitude]: https://github.com/Metalaria/fnirsi-2c53t-link/tree/d1f72bfa0fc1ed9080e0f5291f1469694d4a87c1/sessions/2026-12-09_amplitude
[d-1125]: https://github.com/Metalaria/fnirsi-2c53t-link/blob/d1f72bfa0fc1ed9080e0f5291f1469694d4a87c1/docs/hardware_results_2026-11-25.md
[d-1202]: https://github.com/Metalaria/fnirsi-2c53t-link/blob/d1f72bfa0fc1ed9080e0f5291f1469694d4a87c1/docs/hardware_results_2026-12-02.md
[d-1209]: https://github.com/Metalaria/fnirsi-2c53t-link/blob/d1f72bfa0fc1ed9080e0f5291f1469694d4a87c1/docs/hardware_results_2026-12-09.md
[d-response]: https://github.com/Metalaria/fnirsi-2c53t-link/blob/d1f72bfa0fc1ed9080e0f5291f1469694d4a87c1/docs/response.md
[d-notes]: https://github.com/Metalaria/fnirsi-2c53t-link/blob/d1f72bfa0fc1ed9080e0f5291f1469694d4a87c1/docs/stock_v120_notes.md
