/* Averaged samples on the MCU side: dsp/avg_sample.h, scope_measure_refine(),
 * fft_live_add_frac(). The FPGA's own arithmetic is checked in fpga/tb. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "avg_sample.h"
#include "fft_live.h"
#include "scope_measure.h"

static int checks, fails;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)
#define N 1024
static uint8_t rec[N]; static int8_t fr[N];

static void make(double mean, double amp, double period)     /* what the FPGA would send */
{
    for (int i = 0; i < N; i++) {
        int v = (int)floor((mean + amp * sin(2 * M_PI * i / period)) * 256.0);
        rec[i] = (uint8_t)(v >> 8);
        avg_apply(&rec[i], &fr[i], (uint8_t)v);
    }
}

int main(void)
{
    for (int v = 256; v < 227 * 256; v++) {                  /* every value, exactly */
        uint8_t c = (uint8_t)(v >> 8); int8_t f;
        avg_apply(&c, &f, (uint8_t)v);
        if (avg_fine(&c, &f, 0) != v || abs(v - 256 * c) > 128) { CHECK(0, "%d came back as %d + %d/256", v, c, f); break; }
    }
    checks++;
    uint8_t c = 0; int8_t f = 5; avg_apply(&c, &f, 200);
    CHECK(c == 0 && f == 0, "a clamped sample keeps no fraction");
    c = 7; CHECK(avg_fine(&c, NULL, 0) == 7 * 256, "no fraction: the plain count");

    /* A signal 3 counts high: 8 bits alone cannot measure it. */
    make(100.3, 1.5, 128.0);
    scope_measure_t m;
    scope_measure_record(rec, N, &m);
    const double want_rms = 1.5 / sqrt(2.0);
    const double coarse = fabs(m.pp_robust - 3.0);
    CHECK(!m.fine, "8-bit result claims to be fine");
    scope_measure_refine(rec, fr, N, &m);
    CHECK(m.fine && fabs(m.hi_fine - m.lo_fine - 3.0) < 0.02, "Vpp %.3f counts, want 3", m.hi_fine - m.lo_fine);
    CHECK(fabs(m.ac_rms - want_rms) < 0.005, "Vrms %.4f, want %.4f", m.ac_rms, want_rms);
    CHECK(fabs(m.mean - 100.3) < 0.01, "mean %.3f, want 100.3", m.mean);
    make(100.3, 0.4, 128.0);                                  /* below one count */
    scope_measure_record(rec, N, &m);
    const double rms8 = m.ac_rms;
    scope_measure_refine(rec, fr, N, &m);
    CHECK(fabs(m.ac_rms - 0.4 / sqrt(2.0)) < 0.005, "0.8 counts high: Vrms %.4f", m.ac_rms);
    CHECK(fabs(rms8 - 0.4 / sqrt(2.0)) > 0.02, "control: 8 bits alone got it right too (%.4f, coarse Vpp error %.2f)", rms8, coarse);

    /* The spectrum input carries the fraction and no DC. */
    static int16_t s[N];
    uint16_t n = fft_live_prepare(rec, N, s, N);
    fft_live_add_frac(s, fr, n);
    double worst = 0, sum = 0;
    for (int i = 0; i < n; i++) {
        double w = 0.4 * sin(2 * M_PI * (i + FFT_LIVE_HEAD_SKIP) / 128.0) * FFT_LIVE_GAIN;
        if (fabs(s[i] - w) > worst) worst = fabs(s[i] - w);
        sum += s[i];
    }
    CHECK(worst < 2.5, "spectrum input off by %.1f of %d per count", worst, FFT_LIVE_GAIN);
    CHECK(fabs(sum / n) < 1.0, "spectrum input has DC %.2f", sum / n);

    printf("test_avg_sample: %d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}
