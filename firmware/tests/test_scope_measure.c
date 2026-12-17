/*
 * scope_measure host test — what the badges are allowed to say
 *
 * Build and run:
 *   make -C firmware test-scope-measure
 * or by hand:
 *   gcc -std=gnu11 -Wall -Wextra -Ifirmware/src/ui \
 *       firmware/tests/test_scope_measure.c firmware/src/ui/scope_measure.c \
 *       -lm -o /tmp/t && /tmp/t
 *
 * This compiles the SHIPPED src/ui/scope_measure.c — not a transcription of
 * it (contrast test_waterfall_blit.c, which has to copy its two blit loops
 * because they are entangled with the FFT, the fonts and the AT32 headers).
 * scope_measure.c was deliberately written free of all of that so this test
 * exercises the same object the firmware links.
 *
 * What is asserted, and why each assertion is the interesting one:
 *
 *  1. Known synthetic records in, known numbers out: peak-to-peak, AC RMS,
 *     duty, cycles and period must match closed-form values computed by hand
 *     from the generator parameters.
 *
 *  2. AFFINE INVARIANCE — the load-bearing one. Duty, cycle count and period
 *     must be BIT-IDENTICAL after the record is passed through y = a*x + b
 *     (a > 0), because that is exactly what the missing vertical calibration
 *     would do to these samples. If they survive it, the UI is entitled to
 *     print them today; if they did not, they would be as fake as the
 *     hardcoded "50.0%" they replaced.
 *
 *  3. Silence where there is nothing to say: a flat record and a
 *     noise-only record must come back level_valid = false, so the UI shows
 *     "--" instead of a duty cycle computed from dither.
 *
 * NEGATIVE CONTROL: the same battery is run against two deliberately broken
 * implementations (fixed 128 threshold; no hysteresis). The test only passes
 * if BOTH are caught. That is the proof the assertions have teeth — a check
 * that cannot fail is this project's signature failure mode.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include <stdbool.h>

#include "scope_measure.h"

#define N 1024

typedef void (*measure_fn)(const uint8_t *, uint16_t, scope_measure_t *);

/* ── Broken implementations, for the negative control ─────────────────── */

/* Variant A: threshold hardwired at mid-scale (128) instead of the record's
 * own mid-level. Correct for a signal that happens to sit centred on the ADC
 * midpoint; wrong for everything else — precisely the error an uncalibrated
 * vertical path would introduce. */
static void broken_fixed_threshold(const uint8_t *s, uint16_t n,
                                   scope_measure_t *o)
{
    scope_measure_record(s, n, o);
    if (!o->valid || !o->level_valid) return;

    uint32_t above = 0;
    int state = 0;
    uint16_t rising = 0, first = 0, last = 0;
    for (uint16_t i = 0; i < n; i++) {
        if (s[i] > 128) above++;
        if (state == 0 && s[i] > 128) {
            state = 1;
            if (rising == 0) first = i;
            last = i; rising++;
        } else if (state == 1 && s[i] <= 128) {
            state = 0;
        }
    }
    o->duty_pct = (float)above * 100.0f / (float)n;
    o->cycles = rising;
    o->cycles_valid = (rising >= 2);
    o->period_valid = o->cycles_valid;
    o->period_samples = o->cycles_valid
                        ? (float)(last - first) / (float)(rising - 1) : 0.0f;
}

/* Variant B: correct threshold, but no hysteresis — every noise excursion
 * across the mid-level counts as another cycle. */
static void broken_no_hysteresis(const uint8_t *s, uint16_t n,
                                 scope_measure_t *o)
{
    scope_measure_record(s, n, o);
    if (!o->valid || !o->level_valid) return;

    uint16_t mid2 = (uint16_t)o->min + (uint16_t)o->max;
    int state = 0;
    uint16_t rising = 0, first = 0, last = 0;
    for (uint16_t i = 0; i < n; i++) {
        uint16_t s2 = (uint16_t)(2u * (uint16_t)s[i]);
        if (state == 0 && s2 > mid2) {
            state = 1;
            if (rising == 0) first = i;
            last = i; rising++;
        } else if (state == 1 && s2 <= mid2) {
            state = 0;
        }
    }
    o->cycles = rising;
    o->cycles_valid = (rising >= 2);
    o->period_valid = o->cycles_valid;
    o->period_samples = o->cycles_valid
                        ? (float)(last - first) / (float)(rising - 1) : 0.0f;
}

/* Variant C: the pre-#26 period estimator — integer crossing indices, and the
 * i==0 "rising edge" of a record that starts mid-high-phase counted as a
 * period anchor. That spurious edge inflates (rising-1) and drags the period
 * LOW, worst when few periods fit the window. This is the exact code that
 * shipped before the sub-sample-crossing fix; it must visibly drift. */
static void broken_integer_crossing(const uint8_t *s, uint16_t n,
                                    scope_measure_t *o)
{
    scope_measure_record(s, n, o);
    if (!o->valid || !o->level_valid) return;

    uint16_t mid2  = (uint16_t)o->min + (uint16_t)o->max;
    uint16_t hyst2 = (uint16_t)(o->pp / 4u);
    if (hyst2 < 2u) hyst2 = 2u;
    uint16_t hi_thr2 = (uint16_t)(mid2 + hyst2);
    uint16_t lo_thr2 = (mid2 > hyst2) ? (uint16_t)(mid2 - hyst2) : 0u;

    int state = 0;
    uint16_t rising = 0, first = 0, last = 0;
    for (uint16_t i = 0; i < n; i++) {
        uint16_t s2 = (uint16_t)(2u * (uint16_t)s[i]);
        if (state == 0) {
            if (s2 >= hi_thr2) {
                state = 1;
                if (rising == 0) first = i;
                last = i; rising++;
            }
        } else if (s2 <= lo_thr2) {
            state = 0;
        }
    }
    o->cycles = rising;
    o->cycles_valid = (rising >= 2u);
    o->period_valid = o->cycles_valid;
    o->period_samples = o->cycles_valid
                        ? (float)(last - first) / (float)(rising - 1u) : 0.0f;
}

/* ── Signal generators ────────────────────────────────────────────────── */

static uint8_t clamp8(float v)
{
    if (v < 0.0f) return 0;
    if (v > 255.0f) return 255;
    return (uint8_t)(v + 0.5f);
}

/* Square wave: `period` samples per cycle, high for duty% of each cycle,
 * starting at the beginning of a high phase. */
static void gen_square(uint8_t *b, uint16_t n, uint16_t period,
                       float duty, uint8_t lo, uint8_t hi)
{
    uint16_t high_len = (uint16_t)(period * duty / 100.0f + 0.5f);
    for (uint16_t i = 0; i < n; i++)
        b[i] = ((i % period) < high_len) ? hi : lo;
}

static void gen_sine(uint8_t *b, uint16_t n, uint16_t period,
                     float amp, float offset, float noise_amp)
{
    uint32_t lcg = 12345u;
    for (uint16_t i = 0; i < n; i++) {
        float v = offset + amp * sinf(2.0f * (float)M_PI * (float)i / (float)period);
        if (noise_amp > 0.0f) {
            lcg = lcg * 1103515245u + 12345u;
            float r = (float)((lcg >> 16) & 0xFFFF) / 65535.0f - 0.5f;
            v += 2.0f * noise_amp * r;
        }
        b[i] = clamp8(v);
    }
}

static void gen_const(uint8_t *b, uint16_t n, uint8_t v)
{
    memset(b, v, n);
}

/* Sine with a NON-INTEGER period (samples/cycle) and a start phase, so the
 * crossings fall between samples — the case an integer-index estimator gets
 * wrong. phase = pi/2 starts the record at the peak, mid-high-phase. */
static void gen_sine_f(uint8_t *b, uint16_t n, float period, float amp,
                       float offset, float phase)
{
    for (uint16_t i = 0; i < n; i++) {
        float v = offset + amp * sinf(2.0f * (float)M_PI * (float)i / period + phase);
        b[i] = clamp8(v);
    }
}

/* Apply the affine map an uncalibrated->calibrated vertical path would. */
static void affine(const uint8_t *src, uint8_t *dst, uint16_t n,
                   float a, float b)
{
    for (uint16_t i = 0; i < n; i++)
        dst[i] = clamp8(a * (float)src[i] + b);
}

/* ── Assertion battery ────────────────────────────────────────────────── */

static int g_verbose = 0;

static int chk(const char *what, int ok)
{
    if (g_verbose || !ok)
        printf("      %-46s %s\n", what, ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}

static int near(float got, float want, float tol)
{
    return fabsf(got - want) <= tol;
}

/*
 * Runs every case against `f` and returns the number of failed checks.
 * The real implementation must score 0; each broken one must score > 0.
 */
static int battery(measure_fn f)
{
    static uint8_t buf[N], buf2[N];
    scope_measure_t m, m2;
    int bad = 0;

    /* --- Case 1: 25% duty square, 8 cycles, lo=88 hi=168 --------------
     * mean = 0.25*168 + 0.75*88 = 108
     * var  = 0.25*60^2 + 0.75*20^2 = 1200  ->  ac_rms = 34.64 */
    gen_square(buf, N, 128, 25.0f, 88, 168);
    f(buf, N, &m);
    bad += chk("square: valid", m.valid);
    bad += chk("square: pp == 80", m.pp == 80);
    bad += chk("square: min/max == 88/168", m.min == 88 && m.max == 168);
    bad += chk("square: mean ~= 108", near(m.mean, 108.0f, 0.5f));
    bad += chk("square: ac_rms ~= 34.6", near(m.ac_rms, 34.64f, 0.5f));
    bad += chk("square: duty ~= 25%", near(m.duty_pct, 25.0f, 0.5f));
    bad += chk("square: 8 cycles", m.cycles == 8);
    bad += chk("square: period ~= 128 samples",
               m.period_valid && near(m.period_samples, 128.0f, 0.5f));

    /* --- Case 2: affine-mapped copy of case 1 ------------------------
     * y = 0.4x + 60 maps 88 -> 95, 168 -> 127. Nothing about the shape
     * changed, so the shape measurements must not change either. Note the
     * fixed-128-threshold variant sees NOTHING above threshold here. */
    affine(buf, buf2, N, 0.4f, 60.0f);
    f(buf2, N, &m2);
    bad += chk("affine: still level_valid", m2.level_valid);
    bad += chk("affine: duty identical", m2.duty_pct == m.duty_pct);
    bad += chk("affine: cycles identical", m2.cycles == m.cycles);
    bad += chk("affine: period identical",
               m2.period_valid && m2.period_samples == m.period_samples);
    bad += chk("affine: pp scaled to 32", m2.pp == 32);

    /* --- Case 3: clean sine, 4 cycles, amp 50 about 128 ---------------
     * ac_rms = 50/sqrt(2) = 35.36, duty = 50% */
    gen_sine(buf, N, 256, 50.0f, 128.0f, 0.0f);
    f(buf, N, &m);
    bad += chk("sine: ac_rms ~= 35.4", near(m.ac_rms, 35.36f, 1.0f));
    bad += chk("sine: duty ~= 50%", near(m.duty_pct, 50.0f, 1.5f));
    bad += chk("sine: 4 cycles", m.cycles == 4);
    bad += chk("sine: period ~= 256 samples",
               m.period_valid && near(m.period_samples, 256.0f, 2.0f));

    /* --- Case 4: same sine with +/-4 count noise ----------------------
     * Hysteresis is pp/8 ~ 12 counts, comfortably above the noise, so the
     * cycle count must be unchanged. Without hysteresis it explodes. */
    gen_sine(buf, N, 256, 50.0f, 128.0f, 4.0f);
    f(buf, N, &m);
    bad += chk("noisy sine: still 4 cycles", m.cycles == 4);
    bad += chk("noisy sine: period ~= 256 samples",
               m.period_valid && near(m.period_samples, 256.0f, 4.0f));

    /* --- Case 5: flat DC ---------------------------------------------- */
    gen_const(buf, N, 200);
    f(buf, N, &m);
    bad += chk("flat: valid record", m.valid);
    bad += chk("flat: pp == 0", m.pp == 0);
    bad += chk("flat: ac_rms == 0", m.ac_rms == 0.0f);
    bad += chk("flat: NOT level_valid", !m.level_valid);
    bad += chk("flat: no cycles claimed", !m.cycles_valid && !m.period_valid);

    /* --- Case 6: dither only, pp below the floor ---------------------- */
    gen_sine(buf, N, 37, 2.0f, 128.0f, 0.0f);
    f(buf, N, &m);
    bad += chk("dither: pp < floor", m.pp < SCOPE_MEASURE_MIN_PP);
    bad += chk("dither: NOT level_valid", !m.level_valid);
    bad += chk("dither: no duty claimed", m.duty_pct == 0.0f);

    /* --- Case 6b: robust pp vs impulse noise (EXP-19) ------------------
     * The bench measured raw max-min inflated +4..+10% of the commanded
     * amplitude by noise tails. Model it: a clean square (mass AT the
     * levels, so trimming must cost nothing) plus 4 impulse outliers.
     * Raw pp must see the outliers (that is what raw means) and pp_robust
     * must not — and on the CLEAN record the two must agree exactly. */
    gen_square(buf, N, 25, 50.0f, 88, 168);
    f(buf, N, &m);
    bad += chk("clean square: pp_robust == pp", m.pp_robust == m.pp);
    gen_sine(buf2, N, 256, 50.0f, 128.0f, 0.0f);
    f(buf2, N, &m2);
    bad += chk("clean sine: pp_robust within 2 of pp",
               m2.pp >= m2.pp_robust && (m2.pp - m2.pp_robust) <= 2);
    gen_square(buf, N, 25, 50.0f, 88, 168);
    buf[13] = 255; buf[400] = 0; buf[700] = 250; buf[901] = 3;
    f(buf, N, &m);
    bad += chk("impulses: raw pp inflated to 255", m.pp == 255);
    bad += chk("impulses: pp_robust holds at 80", m.pp_robust == 80);

    /* --- Case 7: degenerate inputs are refused, not guessed ----------- */
    f(NULL, N, &m);
    bad += chk("NULL record: invalid", !m.valid);
    f(buf, 0, &m);
    bad += chk("empty record: invalid", !m.valid);
    f(buf, 1, &m);
    bad += chk("1-sample record: invalid", !m.valid);

    return bad;
}

/*
 * Period-bias sweep (issue #26). A fixed-period sine, recorded starting at the
 * peak so the window opens mid-high-phase, at periods-per-window from ~40 down
 * to ~5. The shipped estimator must stay within a tight bound at every count;
 * the pre-fix integer estimator must drift LOW and worsen as periods thin out.
 * If the control did not drift, the sweep would prove nothing.
 */
static int test_period_sweep(void)
{
    static uint8_t buf[N];
    int bad = 0;

    /* Non-integer so crossings never land on a sample (the integer case is the
     * one that accidentally works). */
    const float P[]  = { 25.6f, 34.13f, 51.2f, 102.4f, 170.67f, 204.8f };
    const int   NP   = (int)(sizeof(P) / sizeof(P[0]));
    float worst_real = 0.0f, worst_ctrl_few = 0.0f;

    printf("period sweep (record starts high; true P vs recovered):\n");
    for (int k = 0; k < NP; k++) {
        gen_sine_f(buf, N, P[k], 90.0f, 128.0f, (float)M_PI * 0.5f);

        scope_measure_t mr, mi;
        scope_measure_record(buf, N, &mr);
        broken_integer_crossing(buf, N, &mi);

        float er = fabsf(mr.period_samples - P[k]) / P[k] * 100.0f;
        float ei = fabsf(mi.period_samples - P[k]) / P[k] * 100.0f;
        if (er > worst_real) worst_real = er;
        if (P[k] >= 170.0f && ei > worst_ctrl_few) worst_ctrl_few = ei;

        printf("   P=%7.2f (%2.0f/win): real %8.3f (%+.2f%%)   int %8.3f (%+.2f%%)\n",
               (double)P[k], (double)(N / P[k]),
               (double)mr.period_samples, (double)er,
               (double)mi.period_samples, (double)ei);

        char what[64];
        snprintf(what, sizeof(what), "P=%.1f: real period within 0.5%%", (double)P[k]);
        bad += chk(what, mr.period_valid && er < 0.5f);
    }

    /* Negative control: the pre-fix estimator has to drift, or the assertions
     * above are testing nothing. At ~5-6 periods the spurious i==0 anchor costs
     * ~1/K, i.e. several percent. */
    bad += chk("integer estimator drifts >2% at ~5-6 periods (control)",
               worst_ctrl_few > 2.0f);
    printf("   worst real %.2f%%, worst integer @ few periods %.2f%%\n",
           (double)worst_real, (double)worst_ctrl_few);
    return bad;
}

/* Trapezoid with linear edges of KNOWN width, for the rise/fall pass (M4).
 * One cycle: R-sample rise lo->hi, H hold at hi, F-sample fall hi->lo, rest at
 * lo. A linear 0..R ramp crosses the 10% and 90% levels at 0.1R and 0.9R, so
 * the 10->90 rise span is exactly 0.8R samples (and the fall 0.8F) — a
 * closed-form target the pass must hit. */
static void gen_trapezoid(uint8_t *b, uint16_t n, uint16_t period,
                          uint16_t R, uint16_t H, uint16_t F,
                          uint8_t lo, uint8_t hi)
{
    for (uint16_t i = 0; i < n; i++) {
        uint16_t p = (uint16_t)(i % period);
        float v;
        if (p < R)                v = lo + (float)(hi - lo) * (float)p / (float)R;
        else if (p < R + H)       v = hi;
        else if (p < R + H + F)   v = hi - (float)(hi - lo) *
                                        (float)(p - (R + H)) / (float)F;
        else                      v = lo;
        int iv = (int)(v + 0.5f);
        if (iv < 0) iv = 0;
        if (iv > 255) iv = 255;
        b[i] = (uint8_t)iv;
    }
}

/* rise/fall (M4): known widths, honest SAMPLES, and affine-invariant. */
static int test_edge_timing(void)
{
    static uint8_t buf[N], buf2[N];
    scope_measure_t m, m2;
    int bad = 0;

    const uint16_t R = 20, H = 30, F = 40;
    gen_trapezoid(buf, N, 128, R, H, F, 40, 210);
    scope_measure_record(buf, N, &m);

    bad += chk("trapezoid: valid + level_valid", m.valid && m.level_valid);
    bad += chk("rise time found", m.rise_valid);
    bad += chk("fall time found", m.fall_valid);
    bad += chk("rise ~ 0.8*R samples", near(m.rise_samples, 0.8f * R, 1.5f));
    bad += chk("fall ~ 0.8*F samples", near(m.fall_samples, 0.8f * F, 1.5f));
    if (g_verbose)
        printf("      rise=%.2f (want %.1f)  fall=%.2f (want %.1f)\n",
               (double)m.rise_samples, 0.8 * R,
               (double)m.fall_samples, 0.8 * F);

    /* Honest-units negative control: rise/fall are in SAMPLES, so an affine
     * y = a*x + b (a > 0) on the samples must not change them — the same
     * property that lets duty and period be shown before vertical cal exists.
     * Halve the amplitude and lift it: the edges keep their sample widths. */
    for (uint16_t i = 0; i < N; i++)
        buf2[i] = (uint8_t)(buf[i] / 2 + 20);
    scope_measure_record(buf2, N, &m2);
    bad += chk("rise invariant under y=x/2+20",
               m2.rise_valid && near(m2.rise_samples, m.rise_samples, 1.0f));
    bad += chk("fall invariant under y=x/2+20",
               m2.fall_valid && near(m2.fall_samples, m.fall_samples, 1.0f));

    /* Silence: a flat record has no edges to time. */
    gen_const(buf, N, 128);
    scope_measure_record(buf, N, &m);
    bad += chk("flat record: no rise/fall", !m.rise_valid && !m.fall_valid);

    return bad;
}

/* Software display trigger (the "dancing trace" fix). The property that matters
 * is phase-lock: two records of the same wave at different phase, each aligned
 * to its own trigger, must overlay. Plus a hysteresis control — without it the
 * trigger fires on threshold noise and the returned phase walks. */
static int test_soft_trigger(void)
{
    int bad = 0;
    uint8_t buf[N];

    /* Clean sine about 128, starting at the midline heading DOWN (phase pi).
     * First RISING crossing of 128 is half a period in (256/2 = 128). */
    gen_sine_f(buf, N, 256.0f, 50.0f, 128.0f, (float)M_PI);
    int idx = scope_measure_find_trigger(buf, N - 320, 128, true, 3);
    bad += chk("rising: crossing found", idx > 0);
    bad += chk("rising: near half period", idx >= 118 && idx <= 138);
    if (idx > 0)
        bad += chk("rising: really crosses up at idx",
                   buf[idx] >= 128 && buf[idx - 1] < 128);

    /* Falling edge on the same record fires almost immediately (starts at 128
     * heading down). */
    int idxf = scope_measure_find_trigger(buf, N - 320, 128, false, 3);
    bad += chk("falling: crossing found", idxf >= 0);
    if (idxf > 0)
        bad += chk("falling: really crosses down at idx",
                   buf[idxf] <= 128 && buf[idxf - 1] > 128);

    /* No qualifying crossing -> -1 (level above the peak; and a flat record). */
    bad += chk("level above peak -> -1",
               scope_measure_find_trigger(buf, N - 320, 250, true, 3) == -1);
    gen_const(buf, N, 128);
    bad += chk("flat record -> -1",
               scope_measure_find_trigger(buf, N - 320, 128, true, 3) == -1);

    /* PHASE LOCK: same wave, two different start phases. After aligning each to
     * its own trigger index, the windows must overlay sample-for-sample. */
    uint8_t wa[N], wb[N];
    gen_sine_f(wa, N, 200.0f, 50.0f, 128.0f, 0.0f);
    gen_sine_f(wb, N, 200.0f, 50.0f, 128.0f, 1.3f);
    int ia = scope_measure_find_trigger(wa, N - 320, 128, true, 3);
    int ib = scope_measure_find_trigger(wb, N - 320, 128, true, 3);
    bad += chk("phaselock: both trigger", ia > 0 && ib > 0);
    if (ia > 0 && ib > 0) {
        int maxd = 0;
        for (int x = 0; x < 180; x++) {
            int d = (int)wa[ia + x] - (int)wb[ib + x];
            if (d < 0) d = -d;
            if (d > maxd) maxd = d;
        }
        bad += chk("phaselock: aligned windows overlay (<=6)", maxd <= 6);
    }

    /* HYSTERESIS CONTROL: threshold noise (127/129 straddle) ahead of the real
     * rising ramp. With hysteresis the trigger waits for the genuine edge in
     * [50,90]; with hyst=0 it fires on the first straddle sample near index 1.
     * If those two are NOT different, hysteresis is doing nothing and this test
     * would pass a broken implementation. */
    for (int i = 0; i < N; i++) {
        if (i < 50)      buf[i] = (i & 1) ? 129 : 127;
        else if (i < 91) buf[i] = (uint8_t)(110 + (i - 50)); /* ramp 110->150 */
        else             buf[i] = 150;
    }
    int idx_h = scope_measure_find_trigger(buf, N - 320, 128, true, 3);
    int idx_0 = scope_measure_find_trigger(buf, N - 320, 128, true, 0);
    bad += chk("hyst: fires on real edge, not noise", idx_h >= 50 && idx_h <= 90);
    bad += chk("hyst CONTROL: hyst=0 fires early on noise", idx_0 >= 0 && idx_0 < 10);
    bad += chk("hyst CONTROL: the two differ", idx_h != idx_0);

    return bad;
}

/* A record on an ADC rail (review of #112): its extremes are the rail's, so
 * any voltage from it must be refused. The flag must be set by one sample at
 * either rail and must stay clear for a record that only comes close. */
/* The rails as a record stores them (adc_rail.h): the acquisition keeps
 * raw - 28, so the top is 227 and the bottom flattens at 1..3. Samples above
 * 227 cannot occur on hardware and are not used here. */
static void clamp_to_adc(uint8_t *b, uint16_t n, uint8_t floor)
{
    for (uint16_t i = 0; i < n; i++) {
        if (b[i] > 227u) b[i] = 227u;
        if (b[i] < floor) b[i] = floor;
    }
}

static int test_clip(void)
{
    static uint8_t b[1024];
    scope_measure_t m;
    int bad = 0;

    gen_sine(b, 1024, 64, 100.0f, 115.0f, 0.0f);          /* 15..215 */
    scope_measure_record(b, 1024, &m);
    bad += chk("sine inside the ADC: not clipped", m.valid && !m.clipped);

    /* Unit #1, review of #112 (2026-12-15): overdriven range 4, 1 kHz 2 Vpp,
     * 204 of 1024 samples flat at 227, Vpp printed 1.767 V. A sine whose
     * top is cut at 227 over about a fifth of the record; the bottom stays
     * clear of the floor, so only the top rail can flag it. */
    gen_sine(b, 1024, 64, 115.0f, 134.0f, 0.0f);          /* 19..249, cut */
    clamp_to_adc(b, 1024, 0u);
    unsigned flat = 0;
    for (int i = 0; i < 1024; i++) flat += (b[i] == 227u);
    scope_measure_record(b, 1024, &m);
    bad += chk("unit #1 r4 record: a fifth flat at 227", flat > 180u && flat < 230u);
    bad += chk("unit #1 r4 record: clipped", m.valid && m.clipped);
    /* Negative control: the rule this replaces could not see it. */
    bad += chk("old 0/255 rule misses it", !(m.min == 0u || m.max == 255u));

    gen_sine(b, 1024, 64, 130.0f, 100.0f, 0.0f);          /* bottom cut */
    clamp_to_adc(b, 1024, 2u);
    scope_measure_record(b, 1024, &m);
    bad += chk("bottom flat at 2: clipped", m.clipped);
    bad += chk("old 0/255 rule misses it too", !(m.min == 0u || m.max == 255u));

    gen_square(b, 1024, 64, 50.0f, 4u, 226u);
    scope_measure_record(b, 1024, &m);
    bad += chk("square at 4 / 226: not clipped", !m.clipped);

    gen_square(b, 1024, 64, 50.0f, 4u, 226u);
    b[700] = 227u;
    scope_measure_record(b, 1024, &m);
    bad += chk("one sample at 227: clipped", m.clipped);

    gen_square(b, 1024, 64, 50.0f, 4u, 226u);
    b[3] = 3u;
    scope_measure_record(b, 1024, &m);
    bad += chk("one sample at 3: clipped", m.clipped);

    gen_square(b, 1024, 64, 50.0f, 4u, 226u);
    b[3] = 0u;
    scope_measure_record(b, 1024, &m);
    bad += chk("one sample at 0: clipped", m.clipped);

    gen_const(b, 1024, 227u);                              /* railed flat */
    scope_measure_record(b, 1024, &m);
    bad += chk("railed flat at 227: clipped", m.clipped);

    scope_measure_record(NULL, 0, &m);
    bad += chk("no record: not clipped", !m.valid && !m.clipped);
    return bad;
}

/*
 * The level gate against single-sample noise (2026-12-16). An idle CH2 is
 * +-1 count of noise, but now and then one spike stretches RAW max-min to 6,
 * and a gate on raw pp then let Duty print 0.1% or 88% for a channel with
 * nothing on it. The gate is on pp_robust. Controls: each refusal below is
 * checked to be one the old raw-pp rule would have PASSED, so these checks
 * can fail; and every real signal in the fixtures must still pass.
 */
static int load_records(const char *path, int with_header,
                        uint8_t (*out)[N], int max)
{
    static char line[16384];
    FILE *fh = fopen(path, "r");
    if (!fh) { printf("FAIL: cannot open %s\n", path); return -1; }
    int count = -1, got = 0;
    while (fgets(line, sizeof line, fh)) {
        if (line[0] == '#' || line[0] == '\n') continue;
        if (count < 0) { count = atoi(line); continue; }
        if (with_header) {                 /* "range code fs drive span" line */
            if (!fgets(line, sizeof line, fh)) break;
        }
        if (got >= max) break;
        char *p = line;
        for (int i = 0; i < N; i++) out[got][i] = (uint8_t)strtol(p, &p, 10);
        got++;
    }
    fclose(fh);
    if (got != count) { printf("FAIL: %s: %d of %d records\n", path, got, count); return -1; }
    return got;
}

static int test_level_gate(void)
{
    static uint8_t buf[N];
    static uint8_t recs[80][N];
    scope_measure_t m;
    int bad = 0;

    /* Synthetic: +-1 dither with one spike to +5. */
    for (int i = 0; i < N; i++) buf[i] = (uint8_t)(127 + (i % 3));
    buf[500] = 133;
    scope_measure_record(buf, N, &m);
    bad += chk("spike: raw pp reaches the floor (old rule would pass)",
               m.pp >= SCOPE_MEASURE_MIN_PP);
    bad += chk("spike: NOT level_valid", !m.level_valid);

    /* Real: CH2 idle on unit #1, 40 records. */
    int n = load_records("tests/fixtures/scope_records_ch2_idle.txt", 0, recs, 80);
    if (n < 0) return bad + 1;
    int refused = 0, old_pass = 0;
    for (int r = 0; r < n; r++) {
        scope_measure_record(recs[r], N, &m);
        if (!m.level_valid) refused++;
        if (m.pp >= SCOPE_MEASURE_MIN_PP) old_pass++;
    }
    printf("   CH2 idle: %d/%d refused; the raw-pp rule would pass %d\n", refused, n, old_pass);
    bad += chk("CH2 idle: every record refused", refused == n);
    bad += chk("CH2 idle: the fixture holds records the old rule passed", old_pass > 0);

    /* Real signals: every record of both sine sets keeps its level. */
    const char *sets[] = { "tests/fixtures/scope_records.txt",
                           "tests/fixtures/scope_records_heldout.txt" };
    for (int k = 0; k < 2; k++) {
        n = load_records(sets[k], 1, recs, 80);
        if (n < 0) { bad++; continue; }
        int kept = 0;
        for (int r = 0; r < n; r++) {
            scope_measure_record(recs[r], N, &m);
            if (m.level_valid) kept++;
        }
        printf("   %s: %d/%d keep level_valid\n", sets[k], kept, n);
        bad += chk("real signals: every record keeps level_valid", kept == n);
    }
    return bad;
}

int main(int argc, char **argv)
{
    g_verbose = (argc > 1 && strcmp(argv[1], "-v") == 0);
    int fail = 0;

    printf("scope_measure: shipped implementation\n");
    int real_bad = battery(scope_measure_record);
    printf("   %d failed check(s) -> %s\n\n", real_bad,
           real_bad == 0 ? "PASS" : "*** FAIL ***");
    if (real_bad) fail = 1;

    printf("negative control A: threshold hardwired at 128\n");
    int a_bad = battery(broken_fixed_threshold);
    printf("   %d failed check(s) -> %s\n\n", a_bad,
           a_bad > 0 ? "control OK (test can fail)" : "*** CONTROL FAILED ***");
    if (a_bad == 0) fail = 1;

    printf("negative control B: no hysteresis on the cycle counter\n");
    int b_bad = battery(broken_no_hysteresis);
    printf("   %d failed check(s) -> %s\n\n", b_bad,
           b_bad > 0 ? "control OK (test can fail)" : "*** CONTROL FAILED ***");
    if (b_bad == 0) fail = 1;

    printf("level gate vs single-sample noise (CH2 idle, 2026-12-16)\n");
    int gate_bad = test_level_gate();
    printf("   %d failed check(s) -> %s\n\n", gate_bad,
           gate_bad == 0 ? "PASS" : "*** FAIL ***");
    if (gate_bad) fail = 1;

    printf("period-bias sweep (issue #26)\n");
    int sweep_bad = test_period_sweep();
    printf("   %d failed check(s) -> %s\n\n", sweep_bad,
           sweep_bad == 0 ? "PASS" : "*** FAIL ***");
    if (sweep_bad) fail = 1;

    printf("edge rise/fall timing (M4 — retires measurement.c)\n");
    int edge_bad = test_edge_timing();
    printf("   %d failed check(s) -> %s\n\n", edge_bad,
           edge_bad == 0 ? "PASS" : "*** FAIL ***");
    if (edge_bad) fail = 1;

    printf("software display trigger (stop the free-run dancing)\n");
    int trig_bad = test_soft_trigger();
    printf("   %d failed check(s) -> %s\n\n", trig_bad,
           trig_bad == 0 ? "PASS" : "*** FAIL ***");
    if (trig_bad) fail = 1;

    printf("records on an ADC rail (review of #112)\n");
    int clip_bad = test_clip();
    printf("   %d failed check(s) -> %s\n\n", clip_bad,
           clip_bad == 0 ? "PASS" : "*** FAIL ***");
    if (clip_bad) fail = 1;

    printf(fail ? "RESULT: FAIL\n" : "RESULT: PASS\n");
    return fail;
}
