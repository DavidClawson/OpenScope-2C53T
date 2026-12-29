# The wedge was the order of the keys

*2026-12-29, bench unit #1*

Eight pull requests went into `main` today, five of them with code from contributors. The first
four firmware ones were merged as one tree: gated on the host, flashed to unit #1,
checked one by one, and only then pushed, so `main` is exactly what ran on the bench.

## What went in

- **One copy of the FPGA bitstream (#188, sbarisic).** The boot loader and the USB diagnostics
  each carried their own 115,638-byte copy; now they share one. The normal image is about
  116 KB smaller. On the unit, after a real power-off so the FPGA started cold: IDCODE
  `0x0120681B` read first, then STATUS `0003F460` with DONE_FINAL set, and the scope captured.
  The first boot, without the power-off, showed STATUS `00000000` and no IDCODE. That's not a
  failure: the FPGA was still running the previous image's design, and a load over a running
  design gets no answer (EXP-107 again). It's why every boot-load check needs the unplug.
- **Frequency between bins (#185, sbarisic).** The fine correction now matches the Hann window
  the record is actually taken with. A 1 kHz sine from the generator read 1000.01 to
  1000.03 Hz, 10 of 10.
- **X-Y in screenshots (#186, sbarisic).** The USB screenshot of the X-Y view used to show the
  labels and an empty square. Now the plot is in it.
- **Freq's hold counts captures (#191, sparsematrix, a first PR).** The reading is held for a
  number of new records, not of screen redraws, which mattered at slow timebases. Checked by eye
  only: Freq stayed at 1.00 kHz through menu redraws.
- **Remote control (#148, s00500).** Tagged GET_STATE, SET_MODE, SET_PARAM and ACTION over USB.
  Ran once more on top of the four above: 51/51 on unit #1, matching the 51/51 s00500 got on
  their own unit.
- **Docs (#184, #193)**: the measured 125 MHz ADC clock (StarF666, #183), StarF666's
  never-flashed calibration page, and the [hold-AUTO results](2026-12-29-holding-auto-gives-the-table-back.md).
- **Simulator (#195)**: a "1 entry needs review" button beside **Download file**, after Lz020316
  showed that a translation missing a `%s` could be downloaded without the page saying so near
  the button (#160).

## The wedge

During the X-Y check, CH2 was turned on and the view switched back to X-Y. Both channels said "clip", and
the plot was a filled wedge with ghosts moving up and down. Over 20 records CH1 sat on a rail
in 6 and CH2 in 14, with levels anywhere from 0 to 227. The timing between the channels was
fine; the levels were jumping.

Four PRs were in that image, so we bisected, with the same steps each time: CH2 on, X-Y,
running. rc3 was clean. `main` without the PRs was clean, both offset DACs still. `main` plus
#186, the one that touched X-Y, was clean. Then the full trial image again, after a cold power
cycle: clean too.

So no image caused it. What was different the first time was the order: CH2 went on while the
scope was **stopped** in X-Y, for the screenshot. The leading guess is the offset servo in the
X-Y view. It corrects on every redraw, about five times a second and even while stopped, not
once per new record, so a large starting error could overshoot. That is not confirmed: the
stopped test we ran couldn't show it, because the frozen record was already centred. It's #194,
with the register addresses to log next time.

The useful part is the shape of the result. When every image in a bisect passes, the variable
was never in the code, and the next step is to repeat the first run's steps, not to split the
PRs further.

## Not checked

The hardware-SPI loader and `h2txdiag` (#188); Freq at the slow timebases #191 is about. Both
are on the bench list, with #194.
