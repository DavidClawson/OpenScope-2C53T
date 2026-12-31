# The arrows forgot what they were for

*2026-12-30, bench unit #1*

The last two items on PepperoniPingu's #146 list went into `main` tonight, along with a fix for
something found while testing them. All three were gated on the host, flashed to unit #1 and
checked there.

## What went in

- **Trigger level in volts (#201).** The Level key and the level popups say `-250mV` or
  `1.98V` instead of a code from 28 to 254. The volts are for the trigger source's channel and
  range, probe included. A range with no calibration still shows the code.
- **Vertical position (#202).** With Arrows on Position, UP and DOWN move the selected channel
  a fifth of a division per press; LEFT and RIGHT still move the trace sideways. The trace, its
  0 V marker and the trigger level move together, and the level keeps its volts. It is refused
  on Autofit, where each trace is stretched to fit and a move wouldn't show.
- **The arrows keep their job (#203).** See below.

## One step, one count

The position moves the trace in hardware. Each channel's input offset is set from the factory
calibration page, using stock's own formula for its position control. Position p puts 0 V at
record 128 + p. That rests on an assumption from last session: one step of the formula moves the
record by exactly one ADC count. It had only been checked on ranges 3 to 9, at one position.

Measured with 0 V in, both channels, positions from −100 to +72 counts:

| Range | CH1 slope | CH2 slope | Worst point off the line |
|---|---|---|---|
| 20 mV/div | 1.003 | 0.997 | 0.9 count |
| 100 mV/div | 1.003 | 1.001 | 1.0 |
| 1 V/div | 1.000 | 1.002 | 0.8 |
| 10 V/div | 1.001 | 1.005 | 0.7 |

So one step is one count, including on the 20 mV range. That range's 0 V sits 7 counts low at
every position, about a quarter of a division, as last session. That is a fixed offset in the most sensitive
ranges, not a scale error, and it is still open.

## The level follows the zero

The FPGA fires on an ADC code, so moving 0 V would leave the level at the old code unless
something moved it too. Now the code moves with the position. Checked with a 1 kHz, 2 Vpp sine
and Normal mode:

| Position | Code at level 0 | Normal triggers in 6 s | Level above the sine |
|---|---|---|---|
| 0 | 156 | 25 | 0 |
| +50 | 206 | 26 | 0 |
| −50 | 106 | 25 | 0 |

The last column is the control: a level above the signal never triggers. At +50 the sine spans
records 153 to 205, so a level left at code 156 would have sat below it and Normal would have
waited.

A review of the first version turned up the opposite problem. It stepped the level relative to
0 V through limits written for 0 V in the middle. With 0 V moved to the bottom, the level stopped
well short of the top of the screen. The limits now count from wherever 0 V is.

## The volts

DC levels from the generator, on range 6 (about 40 mV a count), at positions 0, +50 and −50:

| Input | CH1 reads | CH2 reads |
|---|---|---|
| 0 V | +0.013 / −0.013 / −0.019 V | −0.025 / −0.004 / −0.048 V |
| +1 V | +1.004 / +1.006 / +1.029 V | +1.014 / +0.990 / +1.001 V |
| −1 V | −1.048 / −1.053 / −1.040 V | −1.054 / −1.023 / −1.063 V |

The three positions agree within one count on both channels. −1 V reads about 5 % high on both,
which points at the source or something the channels share, not at the position. On the screen,
the level set on the +1 V trace read `991mV`. One division above it, it read `1.98V`, and the
dotted line was one division above the trace.

## The arrows went back to V/div

On the bench, UP and DOWN kept changing volts/div instead of the position. The softkeys were set
to Auto-hide, and the bar hides 5 seconds after the last key press. When it hid, the arrows went
back to V/div. That was by design, and the manual said so, but nothing on the screen did. So a
pause between presses turned UP from Position into V/div. A position control makes that pause
the usual case: press, look, press again.

Now the bar hides and its menu closes, but the arrows keep what they adjust. While that isn't
V/div, a badge at the right of the selected channel's box in the top bar says what it is: `Pos`,
`Lvl`, `Tol` or `Cur`.

The first version put `Lvl` in the box of the channel the trigger listens to. On the unit, with
CH2 selected, cycling Arrows then moved the badge from CH1's box to CH2's, and it looked like the
channel had changed. Every badge now goes in the selected channel's box. The trigger source is
still shown at the right of the top bar.

## For round 2

Two questions came up on the bench:

- **One trigger, two channels.** There is one trigger, with one source and one level, and its
  dotted line is drawn in the theme's trigger colour whichever channel is the source. It wasn't
  obvious that the line belongs to the source channel only. Drawing it in the source's colour, or labelling it,
  would make that clear.
- **The channel keys.** A press opens the channel's menu, as proposed on #146, so reaching Arrows
  from there takes a Back first. A tap to select and a hold for the menu is the other way round.
  Both have a case.

## Not checked

- The calibration page's values for stock's fastest timebases. Everything here was measured at
  one timebase.
- One unit.
- On the unit, that the badge goes away when the arrows go back to V/div, and the Off setting of
  Softkeys. The host tests cover both.
