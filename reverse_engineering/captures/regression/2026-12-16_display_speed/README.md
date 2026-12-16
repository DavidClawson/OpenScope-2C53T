# Display speed and FFT flicker, unit #1, 2026-12-16

`scripts/drawstat_bench.py` against the device's own counters (`ui drawstat`), 5 s per
view, 1 kHz sine on CH1, plus five Trigger-menu open/close pairs for key-press repaints.
Wall time on the display task (lowest priority), so it includes preemption.

| Repaint | Baseline | LCD driver fast | Final (+ FFT compositor) |
|---|---|---|---|
| FFT view | 125.5 ms | 43.3 ms | 42.6 ms (math 14.6, columns 10.9) |
| Split view | 170.1 ms | 44.6 ms | 42.9 ms |
| Key press, `DCMD_REDRAW_ALL` | 443.8 ms | 60.6 ms | 60.5 ms |
| Time view, full repaint | 359.5 ms | 36.5 ms | 36.3 ms |
| Time view, live compositor | 73.7 ms | 64.7 ms | 64.6 ms |
| Waterfall | 55.5 ms | 39.0 ms | 39.1 ms |
| X-Y | 68.8 ms | 39.7 ms | 39.8 ms |
| Measurement strip | 23.9 ms | 15.1 ms | 14.8 ms |

`ui lcdbench` (scheduler suspended, cycles at 240 MHz):

| Primitive | Before | After |
|---|---|---|
| address window | 7,618 | 207 |
| `lcd_fill_rect`, per pixel | 156 | 34 |
| `lcd_set_pixel` | 7,780 | 403 |
| 320 composed 1-px columns, per pixel | (176 via per-pixel blit) | 61 |

Where the time went: every command byte of a window was followed by `lcd_bus_delay()`
(a 50-count busy loop), although `LCD_EXMC_WRITE_TIMING` already gives every bus write 67 ns;
and the screenshot shadow was updated per pixel with a divide and, for alternating colours,
a 16-entry nearest-colour search.

Side finding, not acted on here: the same loop measured **11 cycles/px in `lcd.c`
(0x0800cc44) and 28 in `usb_debug.c` (0x080222e8)**. Code high in flash runs ~2.5x slower,
consistent with the AT32F403A's zero-wait region being small at EOPB0 = 0xFE. The FFT math,
the fonts and most of the UI link there. Boundary not measured.

The FFT view was judged steady by eye after the compositor (the dB scale, header and axis
labels had blinked a few times a second before). Screenshots cannot show this: they read
the 4-bit shadow, not the panel. Two shadow screenshots (softkey bar, Trigger menu) were
pixel-identical before and after the driver change.

Files: `drawstat_baseline.json` (before), `drawstat_lcd_fast.json` (driver only, #74 as
written), `drawstat_final.json` (this branch).
