# We stopped copying the trigger

*2026-12-18, bench unit #1. FPGA work, branch `fpga-hello`.*

Our own FPGA bitstream now has a hardware trigger, and it does two things
stock's can't: it picks the rising or falling edge itself, and it doesn't pause
for 200 ms after every capture.

## Where it ended

Time from one triggered capture to the next, 201.2 Hz sine:

```
sample rate    stock     ours     captures
50 kS/s        223 ms     26 ms    8.6x as often
25 kS/s        244 ms     46 ms    5.3x
12.5 kS/s      284 ms     87 ms    3.3x
5 kS/s         408 ms    210 ms    1.9x
2.5 kS/s       613 ms    415 ms    1.5x
```

What's left is the time it takes to fill the record, plus 5 ms. These are
captures, not screen redraws. The 50 kS/s figure is with the firmware polling
every 10 ms; at its default 30 ms it is 31 ms.

It also passes all 21 trigger scenarios of the regression suite we use on
stock's bitstream, in one run. One of those scenarios had to change; see below.

## First we copied stock

Stock's FPGA fires on either edge. The firmware then throws away the records
that fired on the wrong one. Our first version did the same, and passed 19 of
the 21 trigger scenarios. The two that failed were "rising" and "falling".

It never picked the wrong edge. It stalled. The test signal is a 2 Hz triangle,
our capture cycle came out almost the same length, and the same edge kept
winning: several wrong ones in a row, all thrown away, and a screen that could
sit still for up to five seconds.

Stock waits about 200 ms after each capture, which breaks that particular
rhythm. So the obvious fix was to copy the wait. We built it, and simulated the
capture loop before putting it on the bench. The wait would have fixed 2.0 Hz
and broken 2.3 and 2.7 Hz. It moves the stall to frequencies the test doesn't
use.

That image was never flashed.

## Then we fixed it

The FPGA now takes the edge as a setting and captures nothing else. There are
no wrong records to throw away, so there is nothing to stall on. Rising and
falling both pass at 2.0, 2.3 and 2.7 Hz, 8 records out of 8 each time, and the
firmware's old filter, still running as a backstop, rejected none.

The simple version of this doesn't work. On a slow ramp, noise carries the
signal back and forth across the trigger level: one level was crossed up to 12
times in a record where 2 crossings are real. "Was below, now above" happens on
falling slopes too. So the signal has to go 4 counts past the level before the
next crossing counts. The noise peaks at about 2.5.

The trigger can also watch CH2, which the firmware already offered and our
earlier image ignored.

## One test changed

The suite has a control that turns edge selection off and expects to see both
edges, to prove the edge check can fail. With no wait, our cycle locks to the
2 Hz signal and gives the same edge 24 times out of 24. That is the old beat
again, now only in the mode nobody would choose. The control now tries 2.7 Hz
if it sees one edge at 2.0, and still has to show both. The rising and falling
checks are unchanged, at 2.0 Hz.

## Also in this image

CH1's top bit, which was stuck at 1 in the previous one. See
[the correction](2026-12-17-the-pin-that-was-a-clock.md#correction-ch1s-top-bit-was-stuck).

## Still open

- The image is built without the FPGA's carry chains. With them, the first
  trigger build answered every command with the same fixed bytes on the bench,
  while simulating correctly. We don't know why yet.
- The record still arrives rotated, and the firmware straightens it out. With
  our own bitstream the FPGA could send it in order.
- It runs at sample rates stock already has. Going faster comes later.

Image: `guest-cap3-coldtrace` on `fpga-hello` (bitstream M66).
