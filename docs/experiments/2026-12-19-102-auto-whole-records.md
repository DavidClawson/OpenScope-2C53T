# EXP-102 — AUTO shows whole records without a trigger

- **Date:** 2026-12-19
- **Unit:** bench unit #1
- **Build:** `make guest-ownfpga-coldtrace`, image `auto3` (686,248 bytes, sha256 `053378ec…`), built before the merge with `main`, which changed no firmware, FPGA or script file
- **Status:** CONFIRMED

## 1. Problem
With our own FPGA design, AUTO showed broken traces when the trigger level missed the
signal (EXP-101 §5b): it read the memory while the FPGA was still writing it.

## 2. Hypothesis
If AUTO asks the FPGA for a record (new register `0C`) and the FPGA finishes and holds it
like any other, no record has a break in it, on or off the level, at any rate. Falsifier:
one phase break in any record.

## 3. Procedure
`scripts/auto_bench.py`: a sine of 37.3 samples per cycle on both channels, at all 18 rate
codes. Each record is fitted in pieces of 64 samples; a jump in phase between two pieces is
a break. Then the rate without a trigger, peak detect, averaging, moved trigger positions,
NORMAL and SINGLE after AUTO, a 2 Hz signal, and the trigger coming back.

Then the five existing suites, to see what the new FPGA design broke.

**Preconditions verified by readback:** FPGA running our design (`0E` → `C3 0E`); the
trigger level is measured to be on the signal; every generator setting is read back.

Logs: [`captures/exp102`](../../reverse_engineering/captures/exp102/).

## 4. Control

| control | expected | measured | passed? |
|---|---|---|---|
| The detector on 400 whole and 400 joined synthetic records | told apart | all 800 | yes |
| The previous design, level off the signal (EXP-101 §5b) | breaks | 14.5 per record at 125 MS/s, 0.7 to 1.2 at slow rates | yes |
| Level on the signal | no records on request | 0 at every rate | yes |
| Level off the signal | records on request | 5 to 280 per rate | yes |

## 5. Results

| Test | Result |
|---|---|
| `auto_bench.py` (new) | 37/37: 0 breaks at all 18 rates, on and off the level |
| `exp22_stability.py --trigger-only` | pass |
| `trig_pos_bench.py` | 40/40 |
| `trig_level_bench.py` | 9/9 |
| `avg_bench.py` | 22/22 |
| `speed_bench.py` | 47/47 |

Records a second without a trigger:

| Code | Rate | Measured | The firmware's waits allow |
|---|---|---|---|
| `04` | 125 MS/s | 29.4 | 30.3 |
| `0D` | 125 kS/s | 23.7 | 24.4 |
| `10` | 12.5 kS/s | 8.6 | 8.8 |
| `12` | 2.5 kS/s | 1.9 | 1.9 |

A 2 Hz signal keeps its trigger in AUTO (0 untriggered records in 6 s at three rates).

### What failed on the way
- **An earlier image of this change** marked a record made on request in the reply that
  identifies the design too, so three suites refused to run. Fixed in the FPGA design; the
  simulation now checks it, and catches the old version.
- **Same image:** a 2 Hz signal lost its trigger at `10`, and the fast rates gave only 15
  records a second. Both fixed in the firmware's waits.
- **First run on `auto3`, 36/37:** `0D` gave 23.7 records a second against a limit of 25,
  which the waits could never reach. The limits are now 90% of what the waits allow: lower
  for `0D`, higher for the other three.
- **Second run, 36/37:** `12` read 1.7 against 1.75, counted over 4 s or about 7 records.
  The check now counts 30 records; the limit stayed.
- **`avg_bench.py`, first run, 21/22:** the cables were swapped, so the check that moves a
  small signal used the generator's CH2 offset, which did not move it at all (known since
  EXP-70). It passed with the cables straight.
- **`exp22_stability.py`:** its check that every AUTO record has a trigger is out of date,
  since AUTO now asks for some. It now requires every record without one to be on request.

## 6. Blind spots
- One unit, direct cables, sine waves. Both channels were fitted, but the script leaves the
  trigger source at its default; CH2 as the source was not tried.
- A break of less than 25° between two pieces is not counted as one.
- Stock's FPGA design has no such request; AUTO without a trigger was not checked there.
- The trigger, position, level and speed suites ran with the generator's two channels
  exchanged to match swapped cables.

## 7. Conclusion
- **Established:** with our design, AUTO shows whole records at every rate, with or
  without a trigger, on this unit.
- **Established:** switching from AUTO to NORMAL or SINGLE showed no record made on request,
  in 6 tries each at 2.5 kS/s, where one is most likely to still be on its way.
- **NOT excluded:** the same fault with stock's design.
