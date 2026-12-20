# Asking for a whole record

*2026-12-19, bench unit #1. FPGA work, our own design.*

AUTO is the trigger mode that keeps drawing when nothing triggers. On our FPGA
design it drew a broken trace: pieces from different moments, joined together. Now
every record is whole. The change is
[#161](https://github.com/DavidClawson/OpenScope-2C53T/pull/161). This is still the
experimental build. The normal firmware uses stock's design and doesn't have it.

## What was wrong

We found it by accident while measuring bandwidth
([EXP-101](../experiments/2026-12-19-101-input-bandwidth.md)). Two points out of 194
didn't fit. In both, the signal barely reached the trigger level.

When no trigger came, AUTO gave up waiting and read the memory while the FPGA was
still writing it. This counts the places in a record where a sine jumps:

| Sample rate | Before | Now |
|---|---|---|
| 125 MS/s | 14.5 | 0 |
| 12.5 MS/s | 5.7 | 0 |
| 5 MS/s | 1.5 | 0 |
| Slower | about 1 | 0 |

At 125 MS/s, 15 was the most the test could count. The old trace also had spikes that
weren't in the signal.

## How it works now

When no trigger has come for a while, AUTO asks the FPGA for a record. The FPGA
finishes it and holds it until it has been read, as it does after a trigger. Each
record says which kind it is.

- A real trigger that comes first wins.
- NORMAL and SINGLE still show only real triggers.
- AUTO waits long enough that a 2 Hz signal keeps its trigger. Once triggers stop, it
  waits less, so the trace moves at up to about 30 records a second.

## What went wrong

**The mark that leaked.** One bit in each reply says "nobody triggered this". In the
first version it also showed up in the reply that identifies our design. The scope
worked, but three of our test scripts decided it was running someone else's FPGA
design and stopped. The simulation now checks that reply too.

**A slow signal lost its trigger.** At one slow time setting, the first version gave
up on a 2 Hz signal between two of its edges. It now waits longer before it asks.

**A limit nothing could meet.** We wanted at least 25 records a second at 125 kS/s and
got 23.7. The firmware's own waits add up to about 41 ms a record, so 24.4 is the most
it can do there. The limits now come from those waits: each is 90% of what's possible.
That lowered one and raised three.

**A generator that didn't move.** The averaging test failed because it shifts a small
signal to six positions, and the signal stayed where it was. Our cables were swapped,
so the test was using the generator's second output, whose offset control doesn't
work. With the cables straight, it passed.

## Tested

On one scope, at all 18 sample rates: the new AUTO test passes 37 of 37. Trigger
position passes 40 of 40, trigger level 9 of 9, averaging 22 of 22, speed 47 of 47,
and the trigger suite passes. Logs are in
[EXP-102](../experiments/2026-12-19-102-auto-whole-records.md).

## What this doesn't show

- **Stock's design.** We haven't checked whether AUTO has the same fault there.
- **Other units.** Everything here comes from one scope.
- **CH2 as the trigger source.** The new test doesn't try it.

The design now uses 75% of the logic.

To try it, see the [guide](../fpga_guide.md). Image: `guest-ownfpga-coldtrace`.
