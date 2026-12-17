# EXP-97: the live time view's 64 ms was its own per-pixel writes, not preemption

- **Date:** 2026-12-16
- **Unit:** bench unit #1
- **Build:** `make guest-coldtrace` from `bench/2026-12-16` on top of 7bf4773
- **Status:** CONFIRMED

## 1. Problem

The live time view (`time-live`, the compositor that repaints the plot band on each new record) took ~64 ms a frame. That is twice the full time-view repaint (`time-full`, ~34 ms), even though it writes fewer pixels (53,760 against 71,000; `ui drawstat`, EXP-95 session). Is that time the compositor's own, or the higher-priority tasks preempting the display task, which runs at priority 1 while the acquisition task runs at 3?

## 2. Hypothesis

`drawstat` measures wall time, so it cannot tell its own cost from preemption, and the two need opposite fixes. A counter of the time the display task spends switched out decides it:
- **If the cost is the compositor's own:** the away time is a small fraction of the 64 ms, and composing each column into a buffer and sending it with one `lcd_blit_rect()` cuts it, as it did for the FFT columns (53 cycles a pixel).
- **If it is preemption:** the away time is most of the 64 ms, and changing the per-pixel path moves nothing.

## 3. Procedure

**Instrument:**
- `traceTASK_SWITCHED_OUT` and `traceTASK_SWITCHED_IN` (`FreeRTOSConfig.h`) call `drawstat_task_out()` and `drawstat_task_in()` with `pxCurrentTCB`.
- When the watched task leaves, the hooks stamp `DWT->CYCCNT`; when it returns, they add the difference to a running total.
- `drawstat_end()` charges each draw with the change in that total. `ui drawstat` prints it as a new `away_us` column, which `scripts/drawstat_bench.py` reads (the column is optional, so older images still parse).
- `main.c` names the display task as the watched task once, at its creation.

**Change under test:** `draw_scope_live_frame()` composes each column segment into `live_col[]`, then sends it with `lcd_blit_rect()` instead of calling `lcd_write_data()` per pixel. The colour logic is untouched; only where each colour goes changed.

**Measurement:** `scripts/drawstat_bench.py` across all views, before and after the change. JSON in `reverse_engineering/captures/exp97/`.

**Preconditions verified by readback:** each install reported its own `Build:`. `--check-bin` passed on the running image and on every new one.

## 4. Control

**Known-answer selftest, `ui drawstat selftest`:** it times a span on the shell task that spins 10 ms and then blocks in `vTaskDelay(20 ms)`, with the display task suspended so it cannot borrow the watch. Expected: wall ~30 ms, away ~20 ms.

**First version: VOID.** `drawstat_begin()` re-pointed the watch at whichever task called it. Run 2 of 3 read **wall 29.4 ms, away 1.3 ms**: the display task drew a frame during the selftest's sleep and took the watch over. In normal use only the display task calls `drawstat_begin()`, but an instrument with that race is wrong. The fix sets the watch explicitly (`drawstat_watch()`); the selftest lends it and takes it back.

**Final version, 8 of 8 runs:** wall 29.3–30.3 ms, away 19.4–20.5 ms. The spread is one `vTaskDelay` tick.

## 5. Results

`scripts/drawstat_bench.py`, unit #1, average µs per draw:

| kind | before, wall | before, away | after, wall | after, away |
|---|---|---|---|---|
| time-live | 64,705 | 826 | **34,188** | 414 |
| time-live (key phase) | 64,860 | 926 | **34,601** | 678 |
| time-full (key phase) | 38,161 | 4,231 | 34,146 | 257 |
| fft | 37,183 | 752 | 37,350 | 912 |
| waterfall | 34,348 | 672 | 34,252 | 689 |

- **Preemption is 1.3% of the old `time-live`** (826 of 64,705 µs). The other 63.9 ms was the compositor: 285 cycles a pixel over 53,760 pixels.
- After the change it is 152 cycles a pixel. Pixel and window counts are identical before and after (53,760 and 320 per draw).
- Every other kind is unchanged within noise, as it should be: none of them use this path.

On screen (`reverse_engineering/captures/exp97/live97b.png`, STOP held over a 1 kHz square at 50 kS/s), the grid, centre lines, trigger line, trigger-position marker, traces and the popup's hole all render as before.

## 6. Blind spots

- **Interrupt time is not in `away`.** An ISR runs on top of whatever task is current, so it is counted as the display task's own time. The TMR3 scan (500 Hz) and SysTick are short; the USB interrupt is busy while `drawstat_bench.py` polls. A kind measured with the shell idle would read slightly lower.
- **Pixel equivalence was not compared bit for bit.** It holds by construction, since the colour expression is unchanged and only its destination moved. The screenshots were checked by eye against this session's earlier ones; a new capture cannot be identical, because the data differs.
- **The remaining 152 cycles a pixel is the compose chain** (up to nine tests a pixel, one of them a `%`). It is not addressed here. The FFT column pass composes in about 53.
- The selftest measures the shell task, not the display task. It checks the mechanism, not the specific wiring of `drawstat_watch(xDisplayTaskHandle)`. The away column moving with the view (`xy` 2–3 ms, the others below 1 ms) shows that wiring is live.

## 7. Conclusion

**Established:** the live time view's 64 ms was its own per-pixel path, not preemption. Composing a column and blitting it halves it, to 34 ms, the same as the full repaint, with the same pixels written. `ui drawstat` now separates a draw's own time from time lost to other tasks, and has a known-answer selftest.

**Excluded:** higher-priority tasks as the cause of the slow live frame (under 1 ms of 64).

**Not established:** a faster compose chain, and the share of interrupt time inside each draw.
