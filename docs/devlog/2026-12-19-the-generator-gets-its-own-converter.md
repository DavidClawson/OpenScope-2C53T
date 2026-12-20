# The generator gets its own converter

*2026-12-19, bench unit #1. Normal firmware.*

The signal generator works. Until now, pressing OK on its screen did nothing in any
image we released. The changes are
[#163](https://github.com/DavidClawson/OpenScope-2C53T/pull/163) and
[#165](https://github.com/DavidClawson/OpenScope-2C53T/pull/165), and they will be in
the next release.

![A triangle on CH1 and a sine on CH2, with an orange G in the top bar](../screenshots/scope-generator-on.png)

The sine on CH2 comes from the scope's own GEN jack. The triangle is from a bench
generator.

## What was wrong

Our firmware sent the generator's signal to the wrong pin. The processor has two
analog outputs, and we used the one that sets CH1's vertical offset. Running the
generator would have moved CH1's trace, so we had switched it off.

@mquerostudio found that the GEN jack is on the other output. @deOliveira-R worked out
the timer and memory path that feed it, on a second unit
([#68](https://github.com/DavidClawson/OpenScope-2C53T/issues/68)). Now each has its
own output, and both can run at once.

Moving it turned up more faults in code that had never run on a scope. The worst: every
signal would have played at twice the frequency on the screen.

## Where it ended

Measured with the scope's own CH2
([EXP-103](../experiments/2026-12-19-103-generator-dac2.md)):

| Set | Measured |
|---|---|
| 1 Hz | 1.0003 Hz |
| 1 kHz | 1000.05 Hz |
| 25 kHz | 24999.98 Hz |
| 3.3 / 2.0 / 1.0 / 0.5 Vpp | 3.33 / 2.06 / 1.03 / 0.48 Vpp |

Sine, square, triangle and sawtooth have the right shape, and CH1 stays where it was.

The generator keeps playing when you leave its screen, so you can look at its signal.
Every other screen now says so: "GEN" in the top bar, or an orange "G" on the scope.

## What went wrong

**A flash that failed and said it worked.** USB dropped while the firmware was being
written. Our flash tool said "Firmware flashed" anyway, with half an image on the
scope. On Linux it never checked that the data had arrived. Now it does
([#164](https://github.com/DavidClawson/OpenScope-2C53T/pull/164)). We tested that by
pulling the cable on purpose.

**A test that fooled itself.** The first run failed 3 of 21 checks, all on frequency.
The generator was fine. Our script fed CH1 a signal with exactly 12 cycles in each
record. The firmware finds where a record starts by looking for a jump in the signal,
and with a whole number of cycles there is no jump. With 12.37 cycles, the last
two runs pass all 21.

**The wrong key steps.** Our install guide said how to leave the calibration backup
screen, and on battery those steps just turn the scope off. They're corrected.

## What this doesn't show

- **True voltage.** The scope measured its own generator. Nobody has checked this
  firmware's output with a separate meter.
- **A load.** Nothing was connected to GEN but the scope.
- **Every setting.** Duty cycle and the 0.1 and 0.2 V amplitudes weren't checked.
- **Other units.** All of this is from one scope.
