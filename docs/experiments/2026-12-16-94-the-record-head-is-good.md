# EXP-94 — The record head is good: HEAD_SKIP was guarding a retired defect

- **Date:** 2026-12-16
- **Unit:** bench unit #1
- **Build:** `make guest-coldtrace` from 740395f (firmware identical to main at 740395f; `Build: Dec 16 2026 13:12:10`)
- **Status:** CONFIRMED

## 1. Problem

`SCOPE_RECORD_HEAD_SKIP = 128` (`scope_record.h`) makes the FFT, the split view and the soft trigger ignore the first 128 samples of every record, and the remote protocol's `WAVEFORM_FRAME` (#47) tells hosts the same. Its comment says "the first 32-64 samples of every record are zeros or a dropout in every trigger mode" (EXP-22/42). EXP-53/54 later replaced that model: the record is a rotation of one continuous segment, un-rotated at its seam when strobed. EXP-58 also removed a stale byte at sample 0. Nothing has re-measured the head since. Does it still need skipping?

## 2. Hypothesis

On current main the head is as good as the body.
- **If true:** in strobed records, block 0 (samples 0..127) shows no more defects than any other 128-sample block. In free-run records, seams fall anywhere and do not cluster in block 0.
- **If false:** block 0 shows a run of zeros or a dropout, or defects concentrated there, as EXP-22/42 described.

## 3. Procedure

`scripts/exp94_record_head.py` (raw records and per-run summaries in `reverse_engineering/captures/exp94/`):

- **Signal:** JDS6600 CH1 to scope CH1: sine, 2 Vpp, 0 V offset. Range 6 (`fpga scope vdiv 1 6`), so the record spans about 29..81. The frequency is set to give ~31 samples per period at each rate: 400 Hz at `0x10`, 800 Hz at `0x0F`, 1600 Hz at `0x0E`.
- **Records:** read from `spi3 frame`. That is the committed record every consumer reads, copied under an unchanged even generation. One record per distinct generation, 40 per set.
- **Strobed set:** NORMAL, level at the record's midpoint through the UI level map (code `0x53`). Records the FPGA handed over (`ord=1`).
- **Free-run set:** AUTO, level `+60` (code `0xDB`, comparator above the top of the signal). Roll reads only (`ord=0`).
- **Detector:** for a sine, `x[n] = c·x[n−1] − x[n−2]` with `c = 2cos ω` fitted per record by least squares. The prediction error is quantisation noise on a clean stretch and large at a dropout, zeros or a seam. Samples 0 and 1 use the backward form. A sample is a defect when `|error| > max(8·robust σ, 6 counts)`. Defects are counted per 128-sample block, and samples at 0 or 255 are counted separately.

**Preconditions verified by readback:**

| what | expected | measured |
|---|---|---|
| build on unit | 13:12:10 image | `Build: Dec 16 2026 13:12:10` |
| timebase in force | display = reg 0x01 | `0x10`, `0x0F`, `0x0E`: "reg 0x01 in force" matched each time |
| trigger level in force | code inside the signal | `code 0x53 in force` |
| strobed records really strobed | PC0 edges climb, `ord=1` | 106 / 122 / 131 PC0 edges during the 40 reads |
| free-run records really free-run | `ord=0` with level off-signal | 40/40 `ord=0` at each rate |

## 4. Control

| control | expected | measured | passed? |
|---|---|---|---|
| synthetic clean sine (55 ± 25, σ 0.7 noise, 200 records) | no defects | 0/200 records flagged | yes |
| synthetic seam (phase jump 1.7 rad at 600) | flagged at 600 | flagged at exactly `[600]` | yes |
| synthetic zero run 10..49 | flagged | flagged at its edges 10, 11, 50, 51; the 0/255 count catches the interior | yes |
| **hardware: free-run records contain a real seam** (EXP-53) | detector finds seams in most records | 31/40, 33/40, 33/40 records flagged at `0x10`/`0x0F`/`0x0E` | yes |
| **hardware: real strobed records with 10..49 zeroed** | block 0 flagged in every record | 40/40 at all three rates (0/255 head count 1600) | yes |

## 5. Results

Records with at least one defect, per 128-sample block (block 0 = what HEAD_SKIP discards):

| rate | set | block 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
|---|---|---|---|---|---|---|---|---|---|
| `0x10` 12.5 kS/s | strobed | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| | free-run | 1 | 5 | 5 | 4 | 5 | 3 | 3 | 5 |
| `0x0F` 25 kS/s | strobed | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| | free-run | 4 | 6 | 3 | 7 | 6 | 3 | 1 | 3 |
| `0x0E` 50 kS/s | strobed | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| | free-run | 6 | 3 | 3 | 8 | 2 | 4 | 2 | 5 |

- **Strobed, 120 records:** two defects in total, both a single sample at exactly **index 0** (one at `0x10`, one at `0x0F`). Samples 1..127 were never defective.
  - Example, `0x10` record 20: sample 0 = 73 where the backward prediction from samples 1 and 2 is 26.2.
  - It is not the record's continuation: the forward prediction after sample 1023 is 52.9.
  - Over the 39 other records at `0x10`, sample 0 sits within 4.0 counts of its prediction (median 1.9).
- **Prediction-error RMS, strobed `0x10`:** head (2..127) 1.56 counts, body 1.52 counts.
- **No sample at 0 or 255** in any head or body of the real sets (the 1600 in the injected set is the injection).
- **Free-run seams fall anywhere:**
  - first-defect index ranges 67..1010 at `0x10`;
  - block 0 holds 1/40, 4/40 and 6/40 of records, in line with the body blocks;
  - HEAD_SKIP never protected a free-run record from its seam.

## 6. Blind spots

- **CH1 only, range 6 only, one amplitude.** CH2 and the sensitive ranges were not captured. A defect that exists only on CH2's path would not be seen.
- **Three rates only** (`0x0E`–`0x10`). `0x0D` and the uncalibrated codes were not tested, and `0x08` (the boot default before the timebase reconcile) is INCOHERENT by EXP-17 anyway.
- **The detector is tuned to a sine.** A defect that keeps the local sine recursion (e.g. a whole-period repeat) is invisible to it. A run of constant values is flagged only at its edges, which is why the 0/255 count runs beside it.
- **The index-0 defect is not explained.** Two cases in 120 are too few to tell a one-sample slip of the un-rotation from a residue of EXP-58's stale byte.
- **The screen was not looked at.** This measures the record, not what is drawn from it.

## 7. Conclusion

- **Established:** on current main the record head is as good as the body at 12.5, 25 and 50 kS/s. The only head defect seen is a single bad sample at index 0, in 2 of 120 strobed records.
- **Excluded:** EXP-22/42's "first 32–64 samples are zeros or a dropout" on this build, at these rates, on CH1.
- **Not established:** the cause of the index-0 sample; behaviour on CH2 or at `0x0D`.
- **Action:** `SCOPE_RECORD_HEAD_SKIP` 128 → 1. That skips only the one index with an observed defect, so the FFT gets 1023 samples instead of 896 and the remote protocol's `head_skip` tells hosts 1. Free-run seams are a different defect (anywhere in the record) and need their own handling. Skipping the head was never that.
