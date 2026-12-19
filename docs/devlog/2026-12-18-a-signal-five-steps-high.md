# A signal five steps high

*2026-12-18, bench unit #1. FPGA work, our own design.*

Our FPGA design can now pull small signals out of the noise, and it can record
long before or long after the trigger. Both are in the experimental build, with
its source in [`fpga/`](../../fpga/).

## Averaging

This is the same 100 mV sine twice. It is only about five converter steps high:

| Normal | Average |
|---|---|
| ![A ragged staircase](../screenshots/scope-average-off.png) | ![A smooth sine](../screenshots/scope-average-on.png) |

The converter makes 12.5 million readings a second, and a slow time setting needs
only a few thousand of them. Normal keeps one reading per sample and drops the
rest. Average keeps the mean of 64 to 4,096 of them, and sends the part after the
decimal point too. The noise itself nudges readings over to the next step now and
then, and that is what lets the mean land between two steps.

| | Normal | Average |
|---|---|---|
| Noise with nothing playing | 9.5 to 9.9 mV | 0.6 to 1.3 mV |
| 2 V sine, Vrms | 712 mV | 712 mV |
| 100 kHz sine sampled at 12.5 kS/s | a false 734 mV signal | 18 mV |
| Steady triggering on the 100 mV sine | at 0 of 3 levels | at 3 of 3 |

The third row is the one to remember. Sampled too slowly, a fast signal turns
into a slow one that looks real. Averaging nearly removes it.

It has two limits. Short pulses fade out, so use peak detect for those. And a
signal only one converter step high can read up to 30% wrong, depending on where
it sits. We think the converter's steps aren't all the same width, and averaging
can't fix that.

## Moving the trigger

The trigger used to sit on the screen. LEFT and RIGHT can now push it off either
edge: up to 848 samples before the middle of the screen, or 57,344 after it. At
12.5 kS/s, that means looking at what happened 4.6 seconds after the trigger. A
popup shows the time.

The FPGA does the waiting, so the trace stays steady however far away the trigger
is. If you change the time setting, an off-screen trigger keeps its distance in
time.

## What went wrong

**A believable trace from the wrong design.** The FPGA keeps its design until it
loses power. When we flashed ours over stock's, the old one kept running and the
scope drew a trace that looked fine and wasn't. The scope now draws nothing, says
"Old FPGA design running", and tells you how to switch it off properly.

**One option, 40% of the logic.** The design had grown to 79% of the FPGA. A
synthesis option meant to help with wide selections was spending hundreds of
cells on them. Turning it off brought the design down to 47%, and made it faster.
With averaging it's at 56%.

**Two wrong expectations.** The first run on the scope passed 20 of 22 checks.
Both failures were in the test: we had assumed equal converter steps, and that
Normal could never trigger on 100 mV. We measured both again, then corrected the
test.

## Tested

On one scope: averaging 22 of 22 checks, trigger position 40 of 40, and the
trigger suite passes. In simulation, every averaged sample is compared with a mean
worked out separately, and four versions we broke on purpose all fail.

## Next

The trigger level still moves in whole converter steps. That's coarse when the
signal is five steps high, so finer levels come next.

To try it, see the [guide](../fpga_guide.md). Image: `guest-ownfpga-coldtrace`.
