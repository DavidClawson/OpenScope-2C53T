# The slow end of flash

*2026-12-16, bench unit #1. EXP-94, EXP-95.*

Two old assumptions were re-measured today, and both turned out to cost something.

## The record head is good (EXP-94)

Since August the FFT, the split view and the soft trigger have skipped the first 128 samples
of every record. The comment said the head was "zeros or a dropout in every trigger mode". That
came from the acquisition model before September, when the record turned out to be a rotation
of one continuous segment, and before the stale byte at sample 0 was fixed. Nobody had looked
at the head again.

`scripts/exp94_record_head.py` captured 120 strobed records at three sample rates and fitted
each one with a sine predictor. A defect is a sample the predictor misses by eight robust sigma.
In 120 records it found two defects, both at exactly index 0. Prediction error over the head was
1.56 counts RMS, against 1.52 over the body. As a control, zeroing samples 10..50 got flagged in
40 records out of 40. Free-run records showed their seam anywhere from sample 67 to 1010, as the
rotation model says they should.

So `SCOPE_RECORD_HEAD_SKIP` is now 1. The FFT transforms 1023 samples instead of 896, and the
split view draws from the left edge.

## Flash above 128 KB is slow (EXP-95)

Earlier today `ui lcdbench` found the same pixel loop running 2.5x slower in one file than in
another. The only difference was where the code was linked. A new shell command, `ui
flashbench`, reads flash at every 16 KB step from a loop that is itself pinned in fast
flash:

| address | cycles per 32-bit read |
|---|---|
| below 0x08020000 | 5.34 |
| 0x08020000 and up | 100 – 151 |

The step is exactly at 128 KB. The app starts at 0x08007000, so about 100 KB of it runs at full
speed and the rest pays twenty times as much or more per data read. (The first run had the
loop in RAM and read 10.24 below the line. Part of that was the loop paying for its own
instruction fetches, since code in SRAM shares its data bus. Moving the loop also kept RAM
code the installer's alone, which a gate test requires.) Everything in `.rodata`
(fonts, FFT tables) and every object that links late is on the slow side.

The text renderer was the worst case. Its inner loop read the glyph byte on every pixel, not
once per eight pixels. Each pixel also called `lcd_write_data()`, and the C aliasing rules
oblige the compiler to reload a `uint8_t` after that call. So every text pixel did a read at
~115 cycles to decide a bus write that costs ~10.

The fix has two parts. `font_draw_char()` now expands a band of glyph rows into a small RAM
buffer, reading each glyph byte once, and blits it. The guest linker script gets a `.fast`
section that pins `font.o` and `fpga.o` at the start of flash. The meter build, base against
both changes, average per draw:

| | before | after |
|---|---|---|
| meter screen redraw | 31.2 ms | 16.8 ms |
| measurement strip | 14.5 ms | 11.8 ms |
| full repaint after a key press | 60.6 ms | 52.7 ms |

A new font test checks every glyph of all six fonts pixel for pixel against an independent
decode of the bitmaps. A deliberately wrong bit order fails it.

Two results were less tidy.

- **The glyph tables can't go in the fast window.** Moving their 20.6 KB in made every view
  slower. The window is already full, so the tables pushed 19 KB of code out of the far end,
  including the 500 Hz button-scan interrupt.
- **The link order shifts the timings.** The coldtrace and coldtrace-meter images run identical
  display code, yet their full repaints differ by 25%, because different functions land on
  each side of 0x08020000. Display timings now compare only within one build type and one
  session. An unrelated commit can move a hot function to the slow side, and nothing in the
  gate checks for that yet.

Still slow, and next: the FFT's own math (~14.5 ms a frame, with its CMSIS tables on the slow
side) and the time view's live redraw (~64 ms, which draws no text, so today's fix couldn't
reach it).

Evidence: `docs/experiments/2026-12-16-94-the-record-head-is-good.md`,
`docs/experiments/2026-12-16-95-flash-zero-wait-window.md`, raw tables in
`reverse_engineering/captures/exp94/` and `exp95/`.
