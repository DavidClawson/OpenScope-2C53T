/*
 * OpenScope 2C53T — frequency measurement from a capture record
 *
 * See scope_freq.h for the evidence behind every threshold here, and for why
 * this carries its own transform instead of calling CMSIS-DSP.
 *
 * Free of hardware and RTOS dependencies so the host tests can drive it with
 * real bench records — see tests/test_scope_freq.c.
 */

#include "scope_freq.h"

#include <math.h>
#include <string.h>

/* Scratch. ~8 KB of .bss against 224 KB of SRAM. Not reentrant.
 *
 * There used to be a third 4 KB array here, a cached Hann table rebuilt
 * whenever n changed. On clean records (no half-record retry) the cache held
 * and cost nothing; the window is now computed inline with the identical
 * expression (bit-identical samples, same test results). The price is ~n
 * software cosf per pass, roughly 1 ms per 1024-sample estimate on the M4F
 * (estimated, not timed), a few times a second: accepted for 4 KB of RAM
 * (RAM diet, 2026-11-11). */
static float fft_re[SCOPE_FREQ_MAX_N];
static float fft_im[SCOPE_FREQ_MAX_N];

/* In-place radix-2 decimation-in-time FFT. n must be a power of two. */
static void fft(uint16_t n)
{
    /* bit-reversal permutation */
    for (uint16_t i = 1u, j = 0u; i < n; i++) {
        uint16_t bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j) {
            float t;
            t = fft_re[i]; fft_re[i] = fft_re[j]; fft_re[j] = t;
            t = fft_im[i]; fft_im[i] = fft_im[j]; fft_im[j] = t;
        }
    }

    for (uint16_t len = 2u; len <= n; len <<= 1) {
        const float ang = -2.0f * (float)M_PI / (float)len;
        const float wr = cosf(ang), wi = sinf(ang);
        for (uint16_t i = 0; i < n; i += len) {
            float cr = 1.0f, ci = 0.0f;
            for (uint16_t k = 0; k < (len >> 1); k++) {
                const uint16_t a = i + k, b = a + (len >> 1);
                const float xr = fft_re[b] * cr - fft_im[b] * ci;
                const float xi = fft_re[b] * ci + fft_im[b] * cr;
                fft_re[b] = fft_re[a] - xr;
                fft_im[b] = fft_im[a] - xi;
                fft_re[a] += xr;
                fft_im[a] += xi;
                const float nr = cr * wr - ci * wi;   /* advance the twiddle */
                ci = cr * wi + ci * wr;
                cr = nr;
            }
        }
    }
}

/*
 * One pass over `n` samples. Fills bin/sharpness; returns false if the record
 * has no usable peak at all (flat, or a peak at an edge bin).
 *
 * `bin` comes back in units of THIS window's bins; the caller scales it to
 * full-record bins so the min-bin rule means one thing.
 */
static bool analyse(const uint8_t *s, uint16_t n, float *bin, float *sharp)
{
    *bin = 0.0f;
    *sharp = 0.0f;

    /* Mean-remove in the same pass that copies, so a large DC pedestal does
     * not eat the window's dynamic range. */
    float sum = 0.0f;
    for (uint16_t i = 0; i < n; i++)
        sum += (float)s[i];
    const float mean = sum / (float)n;

    for (uint16_t i = 0; i < n; i++) {
        const float hann = 0.5f - 0.5f * cosf(2.0f * (float)M_PI * (float)i /
                                              (float)(n - 1u));
        fft_re[i] = ((float)s[i] - mean) * hann;
        fft_im[i] = 0.0f;
    }

    fft(n);

    /* Power spectrum, DC discarded: DC is not a signal and including it would
     * let a pedestal dominate the sharpness figure.
     *
     * Bin 0 is still converted to power, though it stays out of the total and
     * the peak search: it is the left neighbour of a bin-1 peak in the
     * interpolation below. EXP-76 (2026-11-25): it used to be left as the raw
     * real part, which after the mean removal and the window is often
     * NEGATIVE; sqrtf() of it gave NaN, NaN became bin 0 in the harmonic loop,
     * the loop never reached `half`, and the display task spun there forever.
     * A flat, unconnected input puts the peak at bin 1 in most records, so
     * the scope screen froze within seconds at any timebase with a rate. */
    const uint16_t half = (uint16_t)(n >> 1);
    fft_re[0] = fft_re[0] * fft_re[0] + fft_im[0] * fft_im[0];
    float total = 0.0f;
    uint16_t peak = 0;
    float peak_p = 0.0f;
    for (uint16_t k = 1u; k < half; k++) {
        const float p = fft_re[k] * fft_re[k] + fft_im[k] * fft_im[k];
        fft_re[k] = p;                       /* reuse: power in place */
        total += p;
        if (p > peak_p) { peak_p = p; peak = k; }
    }

    if (total <= 0.0f || peak == 0u || peak >= (uint16_t)(half - 1u))
        return false;

    /*
     * Harmonic-aware sharpness (issue #27). A real tone concentrates power in
     * its fundamental mainlobe AND at integer-multiple harmonics; counting only
     * the fundamental mislabels every non-sinusoid as "not a tone". An ideal
     * square puts just 8/pi^2 = 0.811 of its power in the fundamental, the rest
     * in odd harmonics (1/9, 1/25, ... at 3f, 5f, ...), so the old
     * mainlobe-only fraction capped a perfect square at 0.81 — permanently
     * below the 0.90 gate, and every clean square was refused. Summing the
     * harmonic mainlobes lifts a clean square to ~0.95+, while a sine stays at
     * ~0.99 (its harmonics carry ~0) and broadband noise stays low (its power
     * is not concentrated on a harmonic comb). Windows are clamped so they
     * never double-count when a low fundamental bin puts adjacent harmonics
     * within +/-1 bin of each other. For h == 1 this is exactly the old
     * peak+/-1 fraction, so the sine and noise cases are unchanged.
     */
    /* Hann three-bin interpolation (Rife-Vincent class I, order 1).
     * A parabola on linear magnitudes pulls a tone at 8.192 bins down to
     * 8.15. Use the Hann mainlobe ratio for the fractional bin instead.
     * The symmetric (N-1) window leaves a small finite-length error. Done
     * BEFORE the harmonic sum: the harmonics of a tone at bin 32.76 sit at
     * 32.76 * h, not at 33 * h. With integer multiples of the integer peak the
     * windows drift off the comb by 0.24 bin per harmonic, and from h = 7 a
     * square's harmonic power is counted as "not signal": a clean square then
     * reads 0.90-0.91, on the gate, and refuses on quantisation noise alone
     * (EXP-67, unit #3: r7 refused 5 of 6 clean records at 0.73-0.90; the
     * same records read 0.93-0.97 with the windows on the comb). */
    const float m_lo = sqrtf(fft_re[peak - 1u]);
    const float m_pk = sqrtf(fft_re[peak]);
    const float m_hi = sqrtf(fft_re[peak + 1u]);
    if (m_lo > m_pk) return false; /* bin 1 dominated by residual DC */
    const float den = m_lo + 2.0f * m_pk + m_hi;
    float frac = 2.0f * (m_hi - m_lo) / den;
    /* Noise or a second nearby tone can push the ratio past a tie. */
    if (frac > 0.5f) frac = 0.5f;
    if (frac < -0.5f) frac = -0.5f;
    const float fbin = (float)peak + frac;

    /* Reject NaN before the harmonic walk. */
    if (!(fbin >= 0.5f && fbin < (float)half))
        return false;

    {
        float sig = 0.0f;
        uint16_t counted_to = 0u;           /* highest bin already summed */
        /* Bounded as well as guarded: with fbin >= 0.5 the comb reaches
         * `half` by h = 2 * half, so this bound never cuts a real walk short;
         * it only guarantees the display task gets out of here. */
        for (uint16_t h = 1u; h <= (uint16_t)(2u * half); h++) {
            const uint32_t c = (uint32_t)(fbin * (float)h + 0.5f);   /* on the comb */
            if (c + 1u >= half)
                break;
            uint16_t lo = (c > 1u) ? (uint16_t)(c - 1u) : 1u;
            if (counted_to != 0u && lo <= counted_to)
                lo = (uint16_t)(counted_to + 1u);
            const uint16_t hi = (uint16_t)(c + 1u);
            for (uint16_t b = lo; b <= hi; b++)
                sig += fft_re[b];
            counted_to = hi;
        }
        *sharp = sig / total;
    }

    *bin = fbin;
    return true;
}

bool scope_freq_estimate(const uint8_t *samples, uint16_t n,
                         float sample_rate_hz, scope_freq_t *out)
{
    if (out == NULL)
        return false;

    memset(out, 0, sizeof(*out));
    out->why = SCOPE_FREQ_WHY_NO_PEAK;

    if (samples == NULL || n < 64u || n > SCOPE_FREQ_MAX_N ||
        (n & (uint16_t)(n - 1u)) != 0u)
        return false;

    /* A timebase code with no trustworthy rate has no frequency either.
     * Refusing here is the whole contract — see scope_timebase.h. */
    if (!(sample_rate_hz > 0.0f))
        return false;

    float bin = 0.0f, sharp = 0.0f;
    uint16_t win = n;
    const bool got = analyse(samples, n, &bin, &sharp);

    /*
     * Retry on the LAST HALF when the full record is not sharp.
     *
     * Records are torn at random and the tail is the fresher end of a rolling
     * buffer, so the second half is usually clean when the whole is not — one
     * bench record scored 0.380 whole and 0.999 over its last 512. The cost is
     * half the frequency resolution, which is why this is a fallback and not
     * the default: at a fast timebase a low tone needs every bin it can get.
     */
    if (!got || sharp < SCOPE_FREQ_MIN_SHARP) {
        float bin2 = 0.0f, sharp2 = 0.0f;
        const uint16_t h = (uint16_t)(n >> 1);
        if (h >= 64u && analyse(samples + h, h, &bin2, &sharp2) &&
            sharp2 > sharp) {
            /* Express in full-record bins so MIN_BIN means one thing. */
            bin = bin2 * 2.0f;
            sharp = sharp2;
            win = h;
        } else if (!got) {
            return false;
        }
    }

    out->bin = bin;
    out->sharpness = sharp;
    out->window = win;

    /* Sharpness first. FS_LOW tells the user a faster timebase would give an
     * answer, which is only true when there IS a clear periodic signal. The
     * first ordering (samples per period first) put "fs low" on an
     * unconnected CH2 at 50 kS/s: noise peaks at a random bin, often a high
     * one (bench, 2026-12-16). A smeared record is refused as TORN wherever
     * its peak is. */
    if (sharp < SCOPE_FREQ_MIN_SHARP) {
        out->why = SCOPE_FREQ_WHY_TORN;
        return false;                        /* hz stays 0.0f */
    }
    /* A sharp peak at a high bin is the dangerous case: #120's folded 250 Hz
     * scored as a clean square. */
    if (bin * SCOPE_FREQ_MIN_SPP >= (float)n) {
        out->why = SCOPE_FREQ_WHY_FS_LOW;
        return false;
    }
    if (bin < SCOPE_FREQ_MIN_BIN) {
        out->why = SCOPE_FREQ_WHY_LOW_BIN;
        return false;
    }

    out->hz = bin * sample_rate_hz / (float)n;
    out->why = SCOPE_FREQ_WHY_OK;
    return true;
}
