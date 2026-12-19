/*
 * OpenScope 2C53T — frequency measurement from a capture record
 *
 * WHY THIS EXISTS
 * ---------------
 * The measurement badge used to derive frequency by counting rising Schmitt
 * crossings and dividing. Against a known drive that read **+1.6% to +112%
 * wrong** (EXP-13), always high, because the estimator found more crossings
 * than the signal contained. The Freq badge was reverted to blank rather than
 * ship it.
 *
 * EXP-16 established why, and it was not the arithmetic. Three unrelated
 * estimators — edge counting, autocorrelation, and a spectral peak — all failed
 * on the SAME records and all succeeded on the same others. That is not an
 * algorithm problem. **Roughly a fifth to a half of capture records are torn**:
 * their spectral energy is smeared over ~6 adjacent bins instead of
 * concentrated, and one such record was measured at 0.380 coherence over its
 * full length while each 512-sample half scored 0.98. The record is stitched,
 * not noisy.
 *
 * Tearing does not correlate with signal amplitude — records at span 11 measure
 * correctly and records at span 107 are unusable — so it cannot be screened out
 * by a quality gate on the input. It has to be DETECTED PER RECORD.
 *
 * WHAT THIS MODULE DOES
 * ---------------------
 *   1. Spectral peak with parabolic interpolation, on a Hanning-windowed
 *      record — the same method that measured the sample rate to 0.1%.
 *   2. A **sharpness** figure: the fraction of spectral power sitting in the
 *      peak bin and its two neighbours. Clean records score 0.83-1.00, torn
 *      ones 0.54-0.75. The separation is clean and it is what makes a
 *      per-record decision possible at all.
 *   3. If the full record is not sharp, retry on its LAST HALF, which is the
 *      fresher end of a rolling buffer, and keep whichever is better.
 *   4. **Refuse** if the result is still not sharp, or if the peak sits below
 *      bin 4 — where a Hanning mainlobe, which spans the peak +/- 2 bins, would
 *      overlap DC. That is a signal-processing bound, not a fitted threshold,
 *      which is why it is kept even though the current fixture set measures
 *      bin 2.1 correctly: those records are clean, mean-removed sines with no
 *      drift, so they cannot stress DC leakage at all.
 *
 * THE THRESHOLDS, AND WHICH OF THEM ACTUALLY BINDS
 * -------------------------------------------------
 * Swept against 72 bench records re-captured through the FIXED dump (two
 * ranges, three timebase codes, five frequencies, seven amplitudes, bench
 * unit #1, 2026-08-19):
 *
 *     floor  min_bin   answered  WRONG  refused   worst error
 *   0.70-0.90       2        70      0        2         3.9%
 *   0.70-0.90       4        63      0        9         3.1%   <-- shipped
 *   0.70-0.90       6        59      0       13         3.1%
 *
 * **The sharpness floor no longer binds**: every value from 0.70 to 0.90 gives
 * an identical result, because clean reads are essentially never torn — the
 * records this refuses score 0.97-1.00. It is kept at 0.90 anyway, because it
 * costs nothing on good data and is the only thing standing between a future
 * slow-read regression and a silently wrong number. That is exactly the bug it
 * was written for.
 *
 * min_bin is now the sole discriminator, and it is set from the window's
 * mainlobe width rather than fitted to the data. The shipped point answers 88%
 * of the time and is within **3.1%** when it does.
 *
 * A refusal is not a failure. It is the module correctly reporting that this
 * particular record cannot support a frequency, and the caller should hold the
 * previous reading or print nothing.
 *
 * TOO FEW SAMPLES PER PERIOD (issue #120, 2026-12-16)
 * ---------------------------------------------------
 * A 1 kHz square sampled at 1,250 S/s read a steady, sharp 250 Hz: the
 * fundamental itself had folded (1,250 - 1,000), and so had every harmonic,
 * onto the comb of a 250 Hz square. Those samples are IDENTICAL to a real
 * 250 Hz square's; no test on one record can tell them apart. At 2,495 S/s
 * the same square read 499 Hz (its folded 3rd harmonic), then 998, then
 * refused.
 *
 * What a record can be held to is a bound, like MIN_BIN: below
 * SCOPE_FREQ_MIN_SPP samples per period the 3rd harmonic of the reading lies
 * at or past Nyquist, so for any waveform that is not a pure sine the record
 * cannot separate a fundamental from a fold, and both of the readings above
 * sit there (5.0 samples per period). Refused as SCOPE_FREQ_WHY_FS_LOW so
 * the UI can say "fs low": a faster timebase gives the answer. The cost is
 * real and accepted: a clean sine between fs/6 and fs/2, which this module
 * used to read (to 4.2 samples per period on the held-out set), now refuses
 * too. Purity cannot be judged instead: the bench sines at bin 246 carry
 * 4-9% of their power outside the fundamental, as much as a rounded square.
 *
 * Not caught: a fundamental that folds to a LOW frequency (1,000 Hz at
 * 1,100 S/s reads near 100 Hz with plenty of samples per period). Only a
 * second timebase can expose that.
 *
 * WHY NOT CMSIS-DSP
 * -----------------
 * arm_rfft_fast_f32 is linked into every build and would be faster. This module
 * carries its own radix-2 FFT so that tests/test_scope_freq.c exercises **the
 * code that ships**, on the real bench records, rather than a numpy stand-in
 * agreeing with itself. On this target a 1024-point transform costs well under
 * a millisecond, which is nothing for a badge that updates a few times a
 * second. If that ever stops being true, swap the transform and keep the test.
 */

#ifndef SCOPE_FREQ_H
#define SCOPE_FREQ_H

#include <stdint.h>
#include <stdbool.h>

/* Longest record this module will transform. Must be a power of two. */
#define SCOPE_FREQ_MAX_N        1024u

/* Minimum fraction of spectral power in the peak bin +/- 1 for a record to be
 * believed. Measured, see the sweep above. */
#define SCOPE_FREQ_MIN_SHARP    0.90f

/* Below this bin (in FULL-RECORD terms, so the rule means the same thing
 * whichever window was used) the Hanning mainlobe — which spans the peak +/- 2
 * bins — overlaps DC, and the interpolated peak is contending with leakage
 * rather than measuring a tone. A bound from the window, not from a fit. */
#define SCOPE_FREQ_MIN_BIN      4.0f

/* Fewer samples per period than this and the reading's 3rd harmonic is at or
 * past Nyquist (3 * 2 = 6): see "TOO FEW SAMPLES PER PERIOD" above. A bound
 * from the sampling theorem, not from a fit. */
#define SCOPE_FREQ_MIN_SPP      6.0f

/* Why a record was refused (scope_freq_t.why). */
typedef enum {
    SCOPE_FREQ_WHY_OK = 0,      /* answered */
    SCOPE_FREQ_WHY_NO_PEAK,     /* bad arguments, no rate, flat, or no usable peak */
    SCOPE_FREQ_WHY_TORN,        /* not sharp: power smeared off the harmonic comb */
    SCOPE_FREQ_WHY_LOW_BIN,     /* peak below SCOPE_FREQ_MIN_BIN: too close to DC */
    SCOPE_FREQ_WHY_FS_LOW,      /* fewer than SCOPE_FREQ_MIN_SPP samples per period */
} scope_freq_why_t;

typedef struct {
    float    hz;         /* 0.0f when the module declines                    */
    float    bin;        /* interpolated peak, in full-record bins           */
    float    sharpness;  /* 0..1, power in peak +/- 1 over total (ex-DC)     */
    uint16_t window;     /* samples actually used: the full n, or n/2        */
    uint8_t  why;        /* scope_freq_why_t: OK, or the reason it declined  */
} scope_freq_t;

/*
 * Estimate the dominant frequency in a capture record.
 *
 * `samples` is `n` unsigned ADC counts; `n` must be a power of two, at least
 * 64, and at most SCOPE_FREQ_MAX_N. `sample_rate_hz` comes from
 * scope_timebase_sample_rate() and MUST be > 0 — a code with no trustworthy
 * rate has no frequency either, and passing 0 makes this refuse rather than
 * invent one.
 *
 * Returns true and fills `*out` when the record supports a frequency. Returns
 * false otherwise, with `out->hz` set to 0.0f and the diagnostics still filled
 * in so a caller can report WHY it declined.
 */
bool scope_freq_estimate(const uint8_t *samples, uint16_t n,
                         float sample_rate_hz, scope_freq_t *out);

#endif /* SCOPE_FREQ_H */
