# EXP-98: FFT code in the zero-wait window takes 28% off the transform; its tables stay slow

- **Date:** 2026-12-16
- **Unit:** bench unit #1
- **Build:** `make guest-coldtrace` from `bench/2026-12-16` on top of f4f49be (EXP-97)
- **Status:** CONFIRMED (partial: code moved, tables not)

## 1. Problem

The FFT views spend ~13 ms a frame in `fft-math` (input prep plus `fft_process()`). All of that code and its constant tables link above 0x08020000, where flash reads take 100–150 cycles a word against ≤5.34 inside the window (EXP-95). How much of the 13 ms is the slow flash, and which part: the code or the tables?

## 2. Hypothesis

At `FFT_SIZE` 4096, the tables are ~40 KB: `twiddleCoef_rfft_4096` (16 KB), `twiddleCoef_2048` (16 KB) and `armBitRevIndexTable2048` (7.6 KB). That is too big for the window without evicting a lot of other code. The code is ~6 KB and runs as tight loops, so every instruction fetch from slow flash is paid on every pass.
- **If code fetch is a large share:** pinning the FFT code objects in `.fast` cuts `fft-math` substantially, and only the FFT kinds change.
- **If the tables dominate:** pinning the code barely moves `fft-math`.

## 3. Procedure

**Change:** `fft.o`, `arm_rfft_fast_f32.o`, `arm_cfft_f32.o`, `arm_cfft_radix8_f32.o`, `arm_cmplx_mag_f32.o` and `arm_scale_f32.o` are added to `.fast` in `ld/at32f403a_guest.ld`. The tables are unchanged.

**What leaves the window:** a symbol diff against the previous image shows 5,666 B in 61 functions, all background code. The largest are `esp_comm_process`, `buzzer_task`, `battery_update`, the flash-region store and the fault display; none runs per frame. 5,706 B enter.

**Measurement:** `scripts/drawstat_bench.py`, all views. The "before" is the EXP-97 image run in the same session, `reverse_engineering/captures/exp97/drawstat_after.json`.

**Preconditions verified by readback:** the install reported its own `Build:`. `--check-bin` passed on the running image and the new one.

## 4. Control

- **In-run controls:** the kinds that do not touch the FFT. `time-live`, `time-full`, `strip` and `redraw-all` must not move; if they did, the change in layout would be acting on something other than the FFT.
- **The instrument:** `away_us` (EXP-97, validated by its selftest in this session) shows whether a change is preemption.

## 5. Results

Average µs per draw, before → after:

| kind | before | after | change |
|---|---|---|---|
| fft-math (fft view) | 13,291 | 9,447 | −29% |
| fft-math (split view) | 13,130 | 9,289 | −29% |
| fft | 37,350 | 33,547 | −3.8 ms |
| split | 37,702 | 33,945 | −3.8 ms |
| waterfall | 34,252 | 30,615 | −3.6 ms |
| xy | 38,153 | 36,660 | −1.5 ms |
| time-live | 34,188 | 34,363 | +0.5% |
| time-full (keys) | 34,146 | 33,837 | −0.9% |
| redraw-all (keys) | 53,345 | 53,016 | −0.6% |
| fft-cols | 10,619 | 10,597 | 0% |

The FFT kinds gain ~3.7 ms each, which is the `fft-math` gain carried through. The controls move by under 1%. `away_us` stays under 1.5 ms everywhere.

## 6. Blind spots

- **What the remaining 9.3 ms is, split between table reads and arithmetic, is not measured.** An estimate from radix-8 access counts puts the table reads at a large share, but it was not run.
- `xy` gained 1.5 ms, which was not predicted. It may run part of the FFT path, or it may be layout. Not investigated.
- The evicted background code now runs from slow flash. None of it is timed by any bench; the buzzer task's response to a continuity short is the one with a user-visible latency, and the regression's coupling, trigger and mask suites do not exercise it.

## 7. Conclusion

**Established:** about 3.8 ms of the 13.1 ms `fft-math` was instruction fetch from slow flash. Pinning ~6 KB of FFT code recovers it, and every FFT view is ~10% faster per frame. Nothing else moved.

**Not established:** the cost of the 40 KB of tables. Moving them into the window means choosing what else leaves it, which is a layout decision for the whole image, not this change. Cheaper first: `ARM_DSP_CONFIG_TABLES` would stop all the unused CMSIS tables linking. They are 79 KB of flash today (117 KB of tables, 39 KB of them used); dropping them saves flash space but does not speed anything up.
