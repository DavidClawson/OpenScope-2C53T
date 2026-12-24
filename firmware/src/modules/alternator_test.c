/*
 * Alternator ripple analysis. See the header for what it can and cannot tell.
 *
 * Rewritten 2026-12-22, before anything called it. The version before took a
 * healthy alternator's ripple to be 3 pulses a turn (it is 6), guessed the
 * diode count from whether the strongest FFT bin's NUMBER divided by three,
 * and needed 20.6 KB of stack where the display task has 3 KB.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "alternator_test.h"
#include <math.h>
#include <stdbool.h>
#include <string.h>

typedef struct { float re, im; } cpx_t;

/* One DFT bin (Goertzel): no table, no work buffer. */
static cpx_t dft_bin(const int16_t *s, uint16_t n, float mean, uint16_t k)
{
    const float w = 2.0f * 3.14159265f * (float)k / (float)n;
    const float c = 2.0f * cosf(w);
    float s1 = 0.0f, s2 = 0.0f;
    for (uint16_t i = 0; i < n; i++) {
        const float s0 = ((float)s[i] - mean) + c * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    return (cpx_t){ s1 * cosf(w) - s2, s1 * sinf(w) };
}

/* Power of bin b under a Hann window, from three plain bins. */
static float hann_power(cpx_t a, cpx_t b, cpx_t c)
{
    const float re = 0.5f * b.re - 0.25f * (a.re + c.re);
    const float im = 0.5f * b.im - 0.25f * (a.im + c.im);
    return re * re + im * im;
}

static int16_t median3(int16_t a, int16_t b, int16_t c)
{
    if (a > b) { const int16_t t = a; a = b; b = t; }
    if (b > c) b = c;
    return a > b ? a : b;
}

void alternator_ripple(const int16_t *s, uint16_t n, float sample_rate,
                       float volts_per_count, alt_ripple_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!s || n < 256 || n > 2048 || !(sample_rate > 0.0f) || !(volts_per_count > 0.0f))
        return;

    int32_t sum = 0;
    for (uint16_t i = 0; i < n; i++) sum += s[i];
    const float mean = (float)sum / (float)n;

    float sq = 0.0f;
    int16_t lo = median3(s[0], s[1], s[2]), hi = lo;
    for (uint16_t i = 0; i < n; i++) {
        const float d = (float)s[i] - mean;
        sq += d * d;
        if (i > 0 && i < n - 1) {
            const int16_t m = median3(s[i - 1], s[i], s[i + 1]);
            if (m < lo) lo = m;
            if (m > hi) hi = m;
        }
    }
    const float pp = (float)(hi - lo);
    out->rms_v = sqrtf(sq / (float)n) * volts_per_count;
    out->pp_v  = pp * volts_per_count;
    if (pp < ALT_SHAPE_MIN_PP) return;

    /* The strongest line, and the power around it: p[] holds the last five
     * bins, so the sum over peak +/- 2 is ready when the peak is centred. */
    const float bin_hz = sample_rate / (float)n;
    uint16_t first = (uint16_t)(ALT_F_MIN_HZ / bin_hz) + 1u;
    if (first < 3) first = 3;
    float p[5] = { 0 }, total = 0.0f, best = 0.0f, best_sum = 0.0f, best_k = 0.0f;
    cpx_t a = dft_bin(s, n, mean, (uint16_t)(first - 1u));
    cpx_t b = dft_bin(s, n, mean, first);
    for (uint16_t k = first; k < n / 2 + 2; k++) {
        float pk = 0.0f;
        if (k < n / 2 - 1) {                    /* two empty bins flush p[] */
            const cpx_t c = dft_bin(s, n, mean, (uint16_t)(k + 1u));
            pk = hann_power(a, b, c);
            a = b;
            b = c;
        }
        memmove(p, p + 1, 4 * sizeof p[0]);
        p[4] = pk;
        total += pk;
        if (p[2] > best) {
            best = p[2];
            best_sum = p[0] + p[1] + p[2] + p[3] + p[4];
            const float d = p[1] + p[2] + p[3];
            best_k = (float)(k - 2u) + (p[3] - p[1]) / d;
        }
    }
    if (!(total > 0.0f) || !(best > 0.0f)) return;
    out->hz     = best_k * bin_hz;
    out->purity = best_sum / total;
    out->shape  = out->purity >= ALT_PURITY_EVEN ? ALT_SHAPE_EVEN : ALT_SHAPE_UNEVEN;
}

alt_verdict_t alternator_verdict(const alt_ripple_t *r)
{
    if (r->shape == ALT_SHAPE_UNKNOWN)
        return r->rms_v >= ALT_RMS_LOW_V ? ALT_RAISED : ALT_NO_RIPPLE;
    if (r->shape == ALT_SHAPE_UNEVEN)      return ALT_UNEVEN;
    if (r->rms_v >= ALT_RMS_FAULT_V)       return ALT_HIGH;
    if (r->rms_v >  ALT_RMS_LOW_V)         return ALT_RAISED;
    return ALT_NORMAL;
}
