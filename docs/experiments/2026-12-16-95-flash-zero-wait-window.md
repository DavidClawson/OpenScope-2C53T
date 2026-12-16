# EXP-95 — Flash above 128 KB costs ~20x per read, and the text renderer paid it per pixel

- **Date:** 2026-12-16
- **Unit:** bench unit #1
- **Builds:** `make guest-coldtrace` and `make guest-coldtrace-meter` from `bench/2026-12-16` (base = 4d9b33f, EXP-94's image; variants below)
- **Status:** CONFIRMED (the boundary and the font fix); the remaining-cost notes in §7 are predictions

## 1. Problem

`ui lcdbench` (2026-12-16) timed the same pixel loop at 11 cycles/px in `lcd.c` (0x0800CC44) and 28 in `usb_debug.c` (0x080222E8): code high in flash runs ~2.5x slower. The meter screen's steady-state redraw takes ~31 ms against a 16.7 ms budget (`meter_ui` over_budget). Where does flash stop being fast, what does a read past that point cost, and which display code is paying it?

## 2. Hypothesis

The AT32F403A at EOPB0=0xFE serves only the low part of flash with zero wait states, and the text renderer pays the slow region once per pixel.
- **If true:** a timed read loop running from RAM shows a step in cost per word at one address, and does not vary much on either side of it. The glyph loop disassembles to a flash load per pixel, and removing that load cuts the strip and meter redraws.
- **If false:** read cost is flat across flash, so the 2.5x is something else such as alignment or prefetch. Or the per-pixel load is absent or cheap, and the font change leaves strip and meter times where they were.

## 3. Procedure

**Instrument: `ui flashbench`** (commit 3ff969d; moved out of RAM afterwards, see §5). At each 16 KB step from 0x08000000 to 0x080FC000 it reads 512 words sequentially, then 256 words at a 32-byte stride. Each read pattern is timed by DWT with the scheduler suspended. The loop is placed away from the region it measures, so its own instruction fetches cost the same at every address and only the data read is timed: first in `.data.ramfunc` (loads and adds only, no branch out of RAM, `--check-bin` passes), then in the window, see §5. Output: `reverse_engineering/captures/exp95/flashbench_unit1.txt`.

**The glyph loop.** `arm-none-eabi-objdump -d` of `font_draw_char` in the base image. In the opaque loop, each pixel does `ldrb.w r0, [r9, r0]` (the glyph byte) and then `bl lcd_write_data`. The call may store through any pointer and the glyph data is `uint8_t`, so the compiler must reload the byte after every pixel. `font_*.o` rodata links at 0x08088000 and above, and `font.o`'s code at 0x0803072C.

**Changes measured:**
- **A:** `.fast` output section first in flash, holding `font_*.o` rodata (20.6 KB) and `fpga.o` code. Coldtrace only.
- **B:** `.fast` holding `font.o` code (1.1 KB) and `fpga.o` code. `fpga.o` is pinned so the acquisition task stays inside the window, where it already was.
- **C:** `font.c` change only. An opaque glyph is expanded into a 256-pixel static RAM band, then `lcd_blit_rect()`, which writes the bus in a tight loop and the shadow in one pass. Each glyph byte is read once into a register. The transparent path gets the same once-per-byte read.
- **D:** B + C.

**Measurement:** `scripts/drawstat_bench.py`. The scope part is unchanged: five views on a 1 kHz 2 Vpp sine, then key presses. New: a meter phase that polls `ui dump` for 12 s and records each new `draw_meter_screen()` time, taken from that function's own DWT timing, the over_budget counter's source. Every image was installed with `scripts/cdc_flash.py` after `--check-bin`, and the tables were taken back to back on one unit.

**Preconditions verified by readback:** each image reported its own `Build:` after install. Unit #1 runs at 240 MHz, with EOPB0=0xFE as set on this unit since setup (not re-read today). `.fast` contents were checked in the map: `font.o` (9 sections) and `fpga.o` (154), nothing else. Each variant's `font_draw_char` address was confirmed with `nm`: 0x080307D4 in C, 0x0800719C in D.

## 4. Control

- **Flashbench:** the bottom of flash is the reference, and it reads **10.24 cycles/word** sequential at every step from 0x08004000 to 0x0801C000. That fits zero-wait flash, so the loop is able to show a fast region.
- **Display:** base images were re-measured in this session, through the same script, for each build type.
- **Font test:** `tests/test_font.c` now checks every glyph of all six fonts pixel for pixel against an independent bitmap decode. A mutated `font.c` that decodes LSB-first fails all six fonts and the test's own LSB-first control (38/45). The correct code passes 45/45. The 70-row meter digits take up to 18 blits, so the band seam is exercised.

## 5. Results

**Flashbench** (cycles per 32-bit word, 240 MHz):

| region | loop in RAM: sequential | stride 32 B | loop in the window: sequential | stride 32 B |
|---|---|---|---|---|
| 0x08004000 – 0x0801C000 | 10.24 (every step) | 10.0 – 21.0 | 5.34 (every step) | 5.42 – 6.14 |
| 0x08020000 – 0x080FC000 | 107 – 138 | 115 – 145 | 100.7 – 134.5 | 110.6 – 151.4 |

The step falls exactly at **0x08020000 (128 KB)** with both instruments, and the stride makes no difference: there is no data-side line buffer to exploit. The app starts at 0x08007000, so **~100 KB of it is fast**. In the base image that is all of `.text` up to `fpga.o`; `meter_data.o`, `usb_debug.o`, `fft.o`, FreeRTOS `tasks.o`/`queue.o`, all of `.rodata` (fonts, FFT twiddles) and `font.o`'s code sit above it.

**Correction, same day.** The first run (`flashbench_unit1.txt`) timed the loop from `.data.ramfunc`. That broke `test_ramfunc_isolated.py`, which requires the raw-bin walk from the installer to reach every RAM function, so the loop moved to `.text.fast.*`, inside the window (`flashbench_unit1_fastloop.txt`). The fast floor then fell from 10.24 to **5.34 cycles/word**. The RAM loop had been paying for its own instruction fetches: code in SRAM fetches over the same bus its data reads use, whereas code in the window fetches on the I-bus alongside them. The slow side barely moved. So a read past the boundary costs **~20x** a read inside it, not the ~11x first written here and in the f7248d8 commit message. 5.34 is itself mostly loop overhead, so 20x is a lower bound.

**Coldtrace, avg µs** (`reverse_engineering/captures/exp95/coldtrace_*.json`):

| | strip | fft | split | waterfall | xy | time-full | redraw-all |
|---|---|---|---|---|---|---|---|
| base | 15,408 | 42,640 | 43,075 | 39,192 | 41,043 | 45,835 | 70,675 |
| A (font data fast) | 19,733 | 48,574 | 49,164 | 45,137 | 47,904 | 44,402 | 69,628 |
| B (font code fast) | 14,659 | 40,580 | 41,052 | 37,437 | 40,136 | 35,417 | 57,403 |

A was **worse**. `.fast` grew to 34 KB and pushed 19.4 KB of code out of the window, including `TMR3_GLOBAL_IRQHandler` (500 Hz), `input_handle_button`, `scope_cursor_format` and the `trig_edge` helpers. B pushed out 1.4 KB, almost all of it the `trig_edge`/`scope_trigger` functions that already straddled the boundary.

**Meter build, avg µs** (`meter_build_*.json`):

| | strip | fft | waterfall | xy | time-full | redraw-all | meter draw (n) |
|---|---|---|---|---|---|---|---|
| base | 14,490 | 40,869 | 37,404 | 41,283 | 36,557 | 60,559 | **31,195** (12) |
| B placement | 14,387 | 40,150 | 37,168 | 39,250 | 35,419 | 57,269 | 26,626 (4) |
| C font fix | 13,620 | 39,646 | 36,368 | 39,141 | 35,541 | 56,405 | 19,029 (3) |
| D both | 11,773 | 38,255 | 35,404 | 37,713 | 33,764 | 52,660 | **16,771** (6) |

D against base: meter redraw **−46%**, strip −19%, redraw-all −13%, time-full −8%. Meter over_budget was +12 of 12 draws on base and +3 of 6 on D, so it now sits at the 16.7 ms budget rather than at twice it. `time-live` (~64 ms) and `fft-math` (~14.5 ms) did not move in any variant; neither draws text.

## 6. Blind spots

- **The layout lottery.** The two base images run the same display code and differ by 25% on time-full (45,835 vs 36,557 µs) and 14% on redraw-all. Each build type links different code ahead of the display code, so different functions land inside the window. Any code change anywhere can move a hot function across 0x08020000. So display timings compare only within one build type and one session, and a regression in display speed may come from an unrelated commit. Nothing yet guards against that.
- **Instruction fetch above the boundary was not measured directly**, only data reads. The 2.5x code slowdown from `lcdbench`, against 11x for data, says instruction fetch has some prefetch help, but the size of that help is not known.
- **Interrupts were not masked** during flashbench, only the scheduler. An ISR landing in a timed loop inflates that sample, which likely explains the 13–21-cycle stride readings from the RAM loop. The fast floor and the slow floor are both clear despite it.
- **The instrument's own cost is in every number.** The first fast floor was half loop overhead (see the correction in §5), and 5.34 still includes the loop. Ratios are lower bounds.
- **The flash controller's wait-state configuration was not read back.** The 128 KB figure is measured, not taken from the reference manual or confirmed against it. It is one unit at 240 MHz with EOPB0=0xFE; the other EOPB0 setting presumably moves the boundary, and that is untested.
- **Meter sample sizes are small** (3–12 draws in 12 s). The meter's update rate varied between runs, and the script records only draws it sees change. The direction is consistent across all four images, but the per-image averages carry more noise than the scope rows, which have 16–21 draws each.
- **The plain `make` build (`at32f403a_app.ld`, HID bootloader layout) was not changed or measured.** Only `at32f403a_guest.ld` has the `.fast` section.

## 7. Conclusion

**Established:**
- On this unit, flash below 0x08020000 reads at ≤5.3 cycles/word (loop overhead included) and flash above it at ~100–150. The zero-wait window is the first 128 KB of flash, ~100 KB of the app.
- The opaque glyph loop re-read its bitmap byte from slow flash on every pixel. Reading it once per byte and blitting bands roughly halves the cost of text. With `font.o` placed in the window as well, the meter's steady-state redraw falls from 31.2 to 16.8 ms.

**Excluded:** putting the 20.6 KB of glyph tables into the window. The window is full, and evicting 19 KB of code costs more than the tables save. With each byte read once, the tables' slow reads are now ~1 per 8 pixels.

**Not established (next, cheapest first):**
- `fft-math` (~14.5 ms) reads the CMSIS twiddle and bit-reversal tables (~40 KB for a 4096-point real FFT) from slow flash. The prediction is that most of its time is those reads (~20K reads × ~115 cycles ≈ 10 ms). Testable by copying one stage's table to RAM, or by timing the FFT on a fast-flash copy.
- `time-live` (~64 ms) draws no text, so this change could not reach it. Its cost is not yet located.
- A link-order guard: a test that fails when named hot functions (`font_draw_char`, `lcd_blit_rect`, `fpga_warmtest_acq_task`, the TMR3 ISR) link above 0x08020000. That would make the layout lottery visible in the gate.
- Cold code that holds window space while scope or meter run (`fuse_ui` 5.9 KB, `flash_regions` 2.2 KB, `esp_comm` 1.8 KB, `resistor_calc_ui`, `component_ui`, `bode_ui`) could be moved out to make room for FreeRTOS `tasks.o`/`queue.o` or the twiddles.
