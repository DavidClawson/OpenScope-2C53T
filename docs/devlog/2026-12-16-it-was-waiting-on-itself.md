# It was waiting on itself

*2026-12-16, bench unit #1, later the same day. EXP-96, EXP-97, EXP-98, #128.*

The previous entry, [The slow end of flash](2026-12-16-the-slow-end-of-flash.md), ended with two
things still slow: the time view's live redraw (~64 ms) and the FFT's own maths (~13 ms). Both
are faster now. Along the way, a #120 report got a fix and a boot-order report (#128) got a
change that still needs someone to boot it.

## The day's speed gains

Average draw time per frame from `ui drawstat`. Each row compares two images built and measured
in the same session. EXP-95 showed that link order alone can move a repaint by 25% between build
types, so a number here should only be compared with others in its own row.

| what | before | after | where |
|---|---|---|---|
| time view, live redraw | 64.7 ms | **34.2 ms** | EXP-97 |
| FFT maths (fft and split views) | 13.3 ms | **9.4 ms** | EXP-98 |
| FFT view, whole frame | 37.4 ms | **33.5 ms** | EXP-98 |
| split view, whole frame | 37.7 ms | **33.9 ms** | EXP-98 |
| waterfall, whole frame | 34.3 ms | **30.6 ms** | EXP-98 |
| X-Y view, whole frame | 38.2 ms | **36.7 ms** | EXP-98 |
| meter screen redraw | 31.2 ms | **16.8 ms** | EXP-95 (meter build) |
| measurement strip | 14.5 ms | **11.8 ms** | EXP-95 (meter build) |
| full repaint after a key press | 60.6 ms | **52.7 ms** | EXP-95 (meter build) |

Nothing on screen looks different. The same pixels are drawn, just sooner.

## The live time view (EXP-97)

The live redraw writes fewer pixels than a full repaint of the same view (53,760 against
~71,000), yet took nearly twice as long. There were two candidate explanations, and they need
opposite fixes. The display task runs at the lowest priority, so the acquisition, meter and USB
tasks can all take the CPU away in the middle of a frame. Or the redraw's own code is slow.
`drawstat` measured wall time, which counts both.

So `drawstat` got a second clock. FreeRTOS calls a hook every time it switches tasks. Two small
hooks now note when the display task is switched out and add up how long it stays out. `ui
drawstat` prints that as a new `away_us` column: the part of each draw spent waiting on other
tasks.

An instrument like this needs a known answer before it can be trusted, so it has a self-test.
`ui drawstat selftest` times a span that spins for 10 ms and then sleeps for 20 ms, and expects
about 30 ms of wall time with about 20 ms away. **The first version failed it.** One run in three
read 29.4 ms wall and 1.3 ms away. The display task drew a frame during the self-test's sleep and
took over the watch, because `drawstat_begin()` re-pointed it at whichever task called it. In
normal use only the display task calls that, but an instrument with a race in it is wrong. Now
the watch is set once, at boot, and the self-test borrows it and gives it back. It passed 8 times
out of 8: wall 29.3–30.3 ms, away 19.4–20.5 ms.

With that in place, the answer was plain. Of the 64.7 ms, other tasks took **0.8 ms**. The rest
was the redraw itself: 285 CPU cycles a pixel. It set an LCD window and wrote one pixel through
`lcd_write_data()`, which also updates the screenshot copy, every single time. The FFT columns
already avoid this, building a column in a RAM buffer and sending it in one block. The live
redraw now does the same. The colour logic is unchanged; only where each colour goes is new.
It's 152 cycles a pixel now, and **34.2 ms** a frame, the same as a full repaint.

The 152 cycles are still mostly the colour logic (up to nine tests a pixel, one of them a
division). The FFT columns manage about 53. That is the next lever here, if it's wanted.

## The FFT's code goes into the fast window (EXP-98)

The FFT is CMSIS's `arm_rfft_fast_f32` at 4096 points. Its code is about 6 KB, all tight
loops, and it linked above 0x08020000, where every instruction fetch pays the slow flash. Its
tables are about 40 KB and live there too. The question was which of the two costs more.

The test was to pin only the code (six object files) into the fast window and leave the tables
where they are. The FFT maths went from **13.3 to 9.4 ms**, and every FFT view gained about
3.7 ms a frame. The views that don't use the FFT moved by less than 1%, which is the control:
if they had moved, the new layout would have been acting on something else.

Something had to leave the window to make room: 5.7 KB of background code (the ESP link, the
buzzer task, battery reading, the flash-region store, the fault screen). None of it runs every
frame. One thing is untested, though. The continuity beep goes through the buzzer task, and its
~40 ms response wasn't re-measured after the move. A few slow instruction fetches should add
microseconds, not milliseconds, but that's a prediction, not a measurement.

The 40 KB of tables are still slow. Moving them means choosing 40 KB of something else to
evict, and that's a decision about the whole image, not this change. Separately, the build
links all of CMSIS's FFT tables, about 117 KB, when the 4096-point transform uses 39 KB of them.
Dropping the other 79 KB would save flash but not time.

## "fs low" (EXP-96, #120)

sparsematrix stepped a 1 kHz square through the slow timebases and found the Freq badge reading
a steady **250 Hz** at 1,250 S/s: the fundamental folded back below Nyquist. A record like that
is sample for sample a real 250 Hz square, so no test on one record can tell them apart. What
can be checked is a bound. Below 6 samples per period of the reading, the third harmonic is at
or past Nyquist, and the badge now says **"fs low"** instead of a number. Duty and period go to
"--" alongside it. The same folded record had been showing **Duty 60.1%** for a 50% square.

The first version got the order of the checks wrong, and the bench caught it. Noise on an
unconnected CH2 peaks at a random bin, often a high one, so the idle channel said "fs low". That
tells the user a faster timebase will help, which is only true when there's a signal. Smeared
records are now refused first, as torn. 40 real unconnected-input records in the host tests
guard it: 5 of 40 were wrongly labelled under the first order, 0 of 40 now.

What it costs: a clean sine between fs/6 and fs/2, which used to read correctly, now refuses.
And a fundamental that folds down to a low frequency (1,000 Hz at 1,100 S/s reads near 100 Hz,
with plenty of samples per period) isn't caught. Only a second timebase could catch that.

## Booting into the meter (#128)

s00500 read the boot path and found that a plain build which starts in the meter switched the
meter on before the scheduler ran. At that point FreeRTOS's interrupt mask blocks the meter's
serial interrupt. The coldtrace images and the mode key already hand that switch to the meter
task. Now the plain build does too. The disassembly confirms the change, and the coldtrace
images' code is the same as before. It hasn't been booted on hardware: unit #1 runs coldtrace
images, and plain images have lost USB on it before. So #128 stays open until someone running a
plain build tries it.

Evidence: `docs/experiments/2026-12-16-96-fs-low.md`,
`docs/experiments/2026-12-16-97-time-live-cost.md`,
`docs/experiments/2026-12-16-98-fft-code-in-window.md`, raw data in
`reverse_engineering/captures/exp96/`, `exp97/` and `exp98/`.
