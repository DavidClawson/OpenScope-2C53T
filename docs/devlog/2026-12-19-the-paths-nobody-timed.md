# The paths nobody timed

*2026-12-19, bench unit #1. FPGA work, our own design.*

Our FPGA design now samples at 125 MS/s on both channels at once. Until now its
limit was 12.5. The source is in [`fpga/`](../../fpga/), and the change is
[#156](https://github.com/DavidClawson/OpenScope-2C53T/pull/156). It's still the
experimental build. The normal firmware uses stock's design and hasn't changed.

## Where it ended

This is the same 12 MHz sine twice:

| 12.5 MS/s | 125 MS/s |
|---|---|
| ![A slow, clean-looking sine](../screenshots/scope-speed-12m5.png) | ![A fast sine](../screenshots/scope-speed-125m.png) |

The left one looks fine and is wrong. Sampled too slowly, 12 MHz turns into a false
500 kHz. The right one is the real signal. (The `~` before the time setting marked
rates we hadn't measured yet. It's gone from the final firmware.)

| | 12.5 MS/s | 125 MS/s |
|---|---|---|
| Time between samples | 80 ns | 8 ns |
| Time across the screen | 25.6 µs | 2.56 µs |
| CH1 noise around a fitted sine, in converter steps | 0.55 | 0.70 |
| CH2 noise, same test | 0.51 | 0.69 |

All 21 time settings now run at the rate on the label, within 0.02% on both
channels. One differs from stock: 62.5 MS/s where stock has 50.

That corrects something we had published. Our design knew only 6 of the 21
settings. It ran the other 15 at 12.5 kS/s while the screen showed labels of up
to 125 MS/s.

## How it works

The FPGA now holds two recorders. The first takes every converter reading at 12.5
million a second, and does peak detect and averaging. The second has its own clock
and memory, and covers 125, 62.5, 25 and 5 MS/s. It records plain samples only, so
on those settings the Acquire key tells you to pick a slower one.

## What went wrong

It took five versions on the scope.

**Half the rate.** The first version ran its fast settings at exactly half speed.
We had taken our clock from the PLL output stock records with, and assumed it was
125 MHz. It's 62.5. Stock records on both of its edges.

**Samples from the previous record.** About 1 record in 11 began with up to 120
samples left over from the one before. A counter was coming up short by exactly 16
or 128, which means single bits were wrong. That looks like logic that's too slow
for its clock, but the tool said the path needed 3.4 ns of the 8 available.

The tool hadn't checked everything. For this chip, nextpnr gave its smaller logic
cells no delay at all, and left about half the paths out of the report. We fixed
that in our patches, and the build now fails if any path goes untimed.

**A garbled channel.** With CH1 clean, CH2 was wrong at 125 MS/s. We were sending
the converters' clocks through ordinary logic, and they lost their shape on the
way. Stock uses a special register beside each pin. The open tools didn't know
about one of the two, so we added it.

**Two pairs of crossed wires.** Four of CH2's eight data bits were in each other's
places in our pin list: 2 with 3, and 0 with 1. This was wrong at every speed, and
in the design we had already published. A reading was at most 5 steps out, so it
looked like noise.

**A test that failed by chance.** In the final run, the trigger position test
passed 39 of 40. Its peak detect check compared one noisy record with a limit
around zero. Over 24 records the trigger really is about 1.6 samples early on that
signal, because peak detect sees the highest value in each pair. The check now
averages 12 records around that number, and the rerun passed 40 of 40.

## Tested

On one scope: speed 47 of 47 checks, trigger level 9 of 9, trigger position 40 of
40, averaging 22 of 22, and the trigger suite passes.

## What this doesn't show

- **Bandwidth.** More samples don't make the analog input faster. We haven't
  measured how high a frequency it passes.
- **Other units.** Everything here comes from one scope.
- **One stall.** The third version stopped during a falling-edge test. The final one
  passes that test, but we never proved what stopped it.

The design now uses 72% of the logic and all the block memory.

To try it, see the [guide](../fpga_guide.md). Image: `guest-ownfpga-coldtrace`.
