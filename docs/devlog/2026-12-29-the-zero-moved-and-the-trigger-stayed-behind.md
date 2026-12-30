# The zero moved and the trigger stayed behind

*2026-12-29, bench unit #1*

Three pull requests from PepperoniPingu's list on #146 went into `main` tonight, as one stack:
gated on the host, flashed to unit #1 and checked there, then pushed.

## What went in

- **MENU (#198).** A tap moves to the next instrument: scope, meter, signal generator. Holding
  MENU for about 0.8 s opens Settings. Oscilloscope Settings loses the six rows the softkeys
  already have (coupling and probe for each channel, trigger mode and edge).
- **Volts/div in 1-2-5 steps (#199).** 10 mV to 10 V a division. Until now each trace was
  stretched to its own height, so the grid only showed position. Now the trace is drawn at the
  round step, and a division means what the label says. The old stretch is still there, as
  **Settings › Oscilloscope › Vertical: Autofit**.
- **Time/div in 1-2-5 steps (#200).** 200 ns to 50 ms. Every sample rate is a 1-2.5-5 step, so
  32 samples a division always came out 1.28× a round number (12.5 kS/s read 2.56 ms). A
  division now holds 25 samples, and the screen shows 250 of each 1024-sample record.

## Where 0 V was

A fixed scale only helps if 0 V sits on the centre line. The first image put it about 3
divisions low on CH1 and about 1 low on CH2. The boot set both offset references to one fixed
value, and only autofit had hidden that.

The values needed were already on the unit. Stock keeps a baseline and an upper value per range
in the factory calibration page at `0x08006000`, and computes the offset from them. Setting
the codes that formula gives, by hand, put 0 V within 0.04 division on ranges 3 to 9. The
firmware now does the same on every range change, and falls back to the old fixed values when
the page doesn't look like calibration. Measured with nothing set by hand:

| Range | CH1 | CH2 |
|---|---|---|
| 100 mV to 10 V/div | within ±0.04 div | within ±0.04 div |
| 50 mV | −0.11 | −0.09 |
| 20 mV | −0.25 | −0.27 |
| 10 mV | −0.54 | −0.57 |

The three most sensitive ranges still read low, by the same amount when the codes were set by
hand, so it isn't the new code. That one is still open.

## The line under the sine

With 0 V centred, a 1 kHz, 2 Vpp sine looked right on the screen. The dotted trigger line,
though, sat at its bottom edge.

The line was telling the truth. The FPGA fires where the record crosses the level's code
minus 28. Level 0 was code 128, which fires at record 100. On stock, 0 V is at record 100,
so level 0 meant 0 V. Moving 0 V to the centre line (record 128) left the level 28 counts
under it, about 1.1 division at 1 V/div, just below the bottom of the sine.

The trace still looked fine because Auto free-runs when nothing triggers. In Normal it was
plain: at level 0, 0 hardware triggers in 8 seconds, against 27 in Auto. Now one constant holds
0 V, and the screen's centre and the level's zero both come from it. Level 0 is code 156, the same
test gives 33 triggers, and the dotted line runs through the middle of the sine.

The trigger regression (EXP-22) caught the change too: one control there used level +30 to sit
off the middle of the wave. After the fix, +30 was above the wave, and Normal never fired. It
uses +11 now, which is where +30 used to land. With that, 21 of 21 passed.

## Not checked

- The calibration page has values for stock's fastest timebases; 0 V was measured only at one
  timebase.
- One unit. The page has the same layout on the three units dumped so far, but only this one
  was measured.
- By eye, that the trigger marker stays on the crossing while Position moves. EXP-22 checks it
  at three positions.
- Trigger level in volts and a vertical position control, both asked for on #146, are not done.
  Both needed 0 V to be known, which it now is.
