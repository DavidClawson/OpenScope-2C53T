# EXP-104 — AUTO without a trigger on stock's FPGA design

- **Date:** 2026-12-19 to 2026-12-20
- **Unit:** bench unit #1, running stock's FPGA design (`spi3 opread 0E 8` → `80 00 00 …`)
- **Build:** `make guest-coldtrace-meter`, image `seek3` (686,056 bytes, sha256 `ea01f3856a33…`); `seek1` and `seek2` were earlier images of the same change
- **Status:** CONFIRMED, with two known issues (§5c)

## 1. Problem
EXP-102 fixed broken AUTO traces for our own FPGA design and left the same question open for
stock's design, which every release image runs: what does AUTO show when the trigger level
misses the signal?

## 2. Hypothesis
Stock's design has no way to ask for a record (our register `0C`), so the firmware reads the
memory while the FPGA is writing it. If so, records off the level are broken at every rate.
If the firmware instead moves the level into the signal for one record ("aiming"), takes
that whole record and then puts the user's level back, no record off the level has a break.
Falsifier: one break off the level at any rate.

## 3. Procedure
`scripts/auto_stock_check.py`: a sine of 37.3 samples per cycle on both channels, at all
18 rate codes, through `--out` saving every record. Each record is fitted in 64-sample
pieces; a phase jump between two pieces is a break, as in EXP-102. Per rate: NORMAL on the
level, AUTO on the level, AUTO off the level. Then: the rate without a trigger, NORMAL and
SINGLE after AUTO, 2 and 3 Hz signals, the trigger coming back, flat inputs, and level and
timebase changes straight after a timebase change at 500 S/s.

The firmware (`fpga.c`, rules in `src/dsp/acq_seek.h`, tested by `make test-acq-seek`):
- above 5 kS/s, after one fill and the FPGA's pause with no trigger, write the middle of the
  last record (+28) to reg `08` (and the other channel to reg `06` when the source is flat);
  the next handover is shown as an AUTO record, then the user's level is written back;
- at 5 kS/s and below the memory itself is shown, each channel sorted at its own seam;
- `fpga autoseek off` turns all of this off, for the controls.

Then `scripts/exp22_stability.py --trigger-only`, the trigger suite.

**Preconditions verified by readback:** stock's design (above); the build string after each
flash; the trigger level measured to be on the signal; every generator setting read back.

Logs and scripts: [`captures/exp104`](../../reverse_engineering/captures/exp104/).

## 4. Control

| control | expected | measured | passed? |
|---|---|---|---|
| Before the change (`run1`): AUTO off the level | breaks | 5–10 pieces per record at ≥ 12.5 MS/s, 41% torn at 5 MS/s, one jump in 25–100% at ≤ 2.5 MS/s | yes |
| `seek3`, `fpga autoseek off`: `04`, `0F`, `12` | breaks | 12 of 12, 10 of 12, 12 of 12 broken | yes |
| NORMAL on the level, reference for every rate | whole | 17 of 18 rates one piece; `05` see §5c | yes |

## 5. Results

### a. `seek3`, `auto_stock_check.py`: 48/49
AUTO off the level: **0 breaks at all 18 rates**, 1 piece per record, no wild samples.

| | Result |
|---|---|
| Records a second without a trigger | `04` 3.6, `0D` 3.4, `10` 2.8, `12` 33.1 (memory) |
| Flat inputs | 33.1 a second, none aimed |
| NORMAL and SINGLE after AUTO (`10`, `0D`) | 0 untriggered records |
| SINGLE | one real record |
| 2 Hz at `04` / `0D` / `10`, 3 Hz at `0D` | 0 / 0 / 1 / 0 untriggered in 6 s |
| Trigger comes back (1000, 20, 5 Hz) | after 0.4–0.5 s |
| 500 S/s, level or timebase straight after a timebase change | answered in 0.05–0.10 s, triggers (3 of 3) |
| The one failure | `14`, AUTO on the level: 1 of 3 records with a jump (§5c) |

`exp22_stability.py --trigger-only` on `seek2`: 21/21. `seek3` changed only the wait after
an aimed record, a path those tests do not reach; not rerun.

### b. What failed on the way
- **`seek1`, 41/46.** At 500 S/s a level, source or timebase change straight after a
  timebase change was refused (`acq task would not park`). The acquisition loop slept a
  whole fill (2.1 s at 500 S/s) at once, and `fpga_acq_pause()` gives up after 1 s. This was
  there before this change, and is what "the trigger stalls at 500 S/s" was in the first
  runs. The loop now sleeps at most 50 ms at a time.
- **`seek2`, 47/49.** The test's `05` rate needed the NORMAL reference to be one piece (§5c,
  a test fault). And a 2 Hz signal at `10` gave 3 untriggered records in 6 s: the hand-over
  log (`fpga holdlog`) shows records every ~500 ms and, now and then, a 933 ms gap, more than
  AUTO's 793 ms wait. After one aimed record the firmware used the short wait meant for no
  trigger at all (30 ms) and chained more. The short wait now starts after two aimed records
  in a row.

### c. Known issues
- **`05` (50 MS/s): some triggered records hold 64-sample blocks of old data.** 3 of 40 in
  NORMAL, 6 of 40 in AUTO, 11 of 40 in AUTO with the fix off; none of 240 at `04` and `06`
  (`tail05.py`). Not from this change, and not understood. The check allows half the
  records there.
- **`14` (500 S/s), AUTO on the level: about 1 record in 5 has a jump**, with the fix on or
  off: 5 of 25 and 5 of 30 in 20 s each (`show14.py`). The FPGA triggers every 2.3 s in
  every mode (`gap14.py`); between triggers AUTO shows the memory, which can still hold part
  of the last record, and no reordering repairs that. The check reports this case and does
  not judge it.
- **2 Hz at `10`: 0 to 2 untriggered records in 6 s** (5 rounds: 2, 0, 1, 0, 2;
  `twohz_seek3.log`). After an aimed record the next real trigger can take 814 ms, again
  just over the 793 ms wait. A longer wait would cover it, and make the first untriggered
  record later. The firmware before this change gave up after about 480 ms here and showed
  a torn record.

## 6. Blind spots
- One unit, direct cables, sine waves. The trigger source was CH1; CH2 as the source was
  tried only as the fallback for a flat CH1.
- A break of less than 25° between two pieces is not counted as one.
- The aimed level is the middle of the last record. A signal that changes shape between
  records can be aimed at a level it no longer crosses; the firmware then shows the memory
  for 500 ms (`seek_failed`). Not provoked on the bench.
- Square waves, noise and very small signals (span < 8 counts, which are not aimed) were not
  tried off the level.

## 7. Conclusion
- **Established:** with stock's design, AUTO off the level showed whole records at every
  rate on this unit, where it showed records torn into up to 12 pieces before.
- **Established:** at 500 S/s, level and timebase changes were refused for up to 2 s after a
  timebase change; they no longer are.
- **NOT established:** why `05` keeps old blocks, and a fix for AUTO on the level at 500 S/s
  between triggers.
