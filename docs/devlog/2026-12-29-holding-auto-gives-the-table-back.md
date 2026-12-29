# Holding AUTO gives the table back

*2026-12-29, bench unit #1*

On 12-22 we read in stock's code that holding AUTO recalculates the offset table on the
calibration page, the one we had treated as impossible to recreate once lost (#28). Today we
tried it on the unit, with the factory page backed up three times first.

## The way back, first

`cal restore` had never run on hardware, and the test erases the page. So part 0 was:
back up, erase, restore. It worked: blank, then the factory CRC (`C221D02A`) again. The backup
in the W25Q then survived three runs of stock, and the restore worked twice more.

## From the factory table

Stock run once without AUTO changed nothing in the table, only two settings bytes, which shows
it saves at a normal power-off and doesn't touch the table on its own. Then, inputs empty, ten
minutes in scope mode, hold AUTO: "Awaiting auto-correction..." for about 1.5 minutes. After
POWER off the table had 48 entries rewritten and **117 of 120 within one ADC code** of the
factory values. A second run: **120 of 120**, and the three that had strayed in the first came
back.

## From a lost page

Then the case #28 is about. Page erased, stock started from its built-in defaults (it asked for
the language; 18 of 120 entries happen to be close, as the emulator predicted), ten minutes,
hold AUTO. This time the box stayed about 4-5 minutes. **116 of 120 within one ADC code**, none
further than 11 DAC codes, median difference 0. The four over the line are neighbours, all a
little low: the routine seems to stop just short when it comes from below.

So a unit that lost its page can get this table back with stock and one long press. One unit,
though, and it only covers the table: volts per division, the meter and the rest of the page
are not part of it. And the emulator says a voltage left on an input would shift every entry
with nothing on the screen to say so.

## The rest of the session

- **Remote control (#148):** 51/51 on stock's FPGA design, 54/54 on ours.
- **ADC codes (#173):** at 125 MS/s CH2 nearly skips `0x38`, `0x6C` and `0x78` (7-28% of their
  neighbours). They stay with CH2 when the cables are swapped, and are already narrow at
  12.5 MS/s. The script's first runs were VOID: the triangle didn't cover the screen on range 7.
- **Register writes (#173):** none lost in 12,297, every deliberate omission noticed.
- **FPGA reload (EXP-107):** a live load doesn't reach the FPGA, while a pinhole reset does. The
  load command's "CONFIG TOOK" came from a status read on a closed port: one more stable wrong
  number.

Evidence: [EXP-105](../experiments/2026-12-23-105-hold-auto-calibration.md),
[EXP-106](../experiments/2026-12-23-106-adc-codes-and-register-writes.md), EXP-107 (#182).
