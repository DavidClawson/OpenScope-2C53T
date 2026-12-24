/*
 * Test suite for automotive diagnostic modules:
 *   - Relative Compression Test
 * (the alternator has its own: test_alternator.c)
 *
 * Build (native):
 *   gcc -o tests/test_automotive tests/test_automotive.c \
 *       src/modules/compression_test.c \
 *       -lm -Isrc/modules
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "compression_test.h"

static int tests_run    = 0;
static int tests_passed = 0;
static int tests_failed = 0;

#define ASSERT_TRUE(cond, msg) do { \
    tests_run++; \
    if (cond) { tests_passed++; printf("  PASS: %s\n", msg); } \
    else      { tests_failed++; printf("  FAIL: %s\n", msg); } \
} while(0)

#define ASSERT_NEAR(val, expected, tol, msg) do { \
    tests_run++; \
    float _v = (float)(val), _e = (float)(expected); \
    if (fabsf(_v - _e) <= (float)(tol)) { tests_passed++; printf("  PASS: %s (%.2f ~ %.2f)\n", msg, _v, _e); } \
    else { tests_failed++; printf("  FAIL: %s (got %.2f, expected %.2f, tol %.2f)\n", msg, _v, _e, (float)(tol)); } \
} while(0)

/* -----------------------------------------------------------------------
 * Helper: generate synthetic cranking current waveform
 * Each cylinder gets a Gaussian-shaped current peak.
 * amplitudes[ncyl] sets the relative height of each cylinder's peak.
 * ----------------------------------------------------------------------- */
static void generate_cranking_waveform(int16_t *buf, uint32_t len,
                                        uint8_t ncyl, uint8_t num_cycles,
                                        const float *amplitudes,
                                        float baseline)
{
    memset(buf, 0, len * sizeof(int16_t));

    /* Space peaks evenly across the buffer */
    uint16_t total_peaks = ncyl * num_cycles;
    float spacing = (float)len / (float)(total_peaks + 1);
    float peak_width = spacing * 0.2f; /* Gaussian sigma */

    for (uint16_t p = 0; p < total_peaks; p++) {
        float center = spacing * (float)(p + 1);
        uint8_t cyl = p % ncyl;
        float amp = amplitudes[cyl];

        /* Draw Gaussian peak */
        int start = (int)(center - peak_width * 4);
        int end   = (int)(center + peak_width * 4);
        if (start < 0) start = 0;
        if (end >= (int)len) end = (int)len - 1;

        for (int i = start; i <= end; i++) {
            float x = (float)i - center;
            float g = amp * expf(-(x * x) / (2.0f * peak_width * peak_width));
            float val = baseline + g;
            if (val > 32767.0f) val = 32767.0f;
            if (buf[i] < (int16_t)val) {
                buf[i] = (int16_t)val;
            }
        }
    }

    /* Fill non-peak regions with baseline */
    for (uint32_t i = 0; i < len; i++) {
        if (buf[i] == 0) buf[i] = (int16_t)baseline;
    }
}

/* =======================================================================
 * Compression Test Cases
 * ======================================================================= */

static void test_compression_equal_cylinders(void)
{
    printf("\n--- Compression: 4 equal cylinders ---\n");

    compression_config_t cfg = {
        .num_cylinders = 4,
        .firing_order = {1, 3, 4, 2},
        .pass_threshold_pct = 85.0f,
        .cranks_to_average = 3,
    };
    compression_init(&cfg);

    float amps[4] = {1000.0f, 1000.0f, 1000.0f, 1000.0f};
    int16_t waveform[4000];
    generate_cranking_waveform(waveform, 4000, 4, 3, amps, 100.0f);

    compression_result_t res;
    compression_analyze(waveform, 4000, 10000.0f, &res);

    ASSERT_TRUE(res.valid, "Result is valid");
    ASSERT_TRUE(res.num_cylinders == 4, "4 cylinders reported");

    for (int i = 0; i < 4; i++) {
        char msg[64];
        snprintf(msg, sizeof(msg), "Cyl %d relative ~100%%", i);
        ASSERT_NEAR(res.relative_pct[i], 100.0f, 5.0f, msg);
        snprintf(msg, sizeof(msg), "Cyl %d PASS", i);
        ASSERT_TRUE(res.pass[i], msg);
    }

    ASSERT_NEAR(res.variation_pct, 0.0f, 5.0f, "Low variation");
}

static void test_compression_weak_cylinder(void)
{
    printf("\n--- Compression: 1 weak cylinder (70%%) ---\n");

    compression_config_t cfg = {
        .num_cylinders = 4,
        .firing_order = {1, 3, 4, 2},
        .pass_threshold_pct = 85.0f,
        .cranks_to_average = 3,
    };
    compression_init(&cfg);

    /* Cylinder 2 (index 2) is weak at 70% */
    float amps[4] = {1000.0f, 1000.0f, 700.0f, 1000.0f};
    int16_t waveform[4000];
    generate_cranking_waveform(waveform, 4000, 4, 3, amps, 100.0f);

    compression_result_t res;
    compression_analyze(waveform, 4000, 10000.0f, &res);

    ASSERT_TRUE(res.valid, "Result is valid");
    ASSERT_TRUE(res.pass[0], "Cyl 0 PASS");
    ASSERT_TRUE(res.pass[1], "Cyl 1 PASS");
    ASSERT_TRUE(!res.pass[2], "Cyl 2 FAIL (weak)");
    ASSERT_TRUE(res.pass[3], "Cyl 3 PASS");
    ASSERT_TRUE(res.weakest_cylinder == 2, "Weakest = cyl 2");
    ASSERT_NEAR(res.relative_pct[2], 70.0f, 5.0f, "Weak cyl ~70%");
    ASSERT_TRUE(res.variation_pct > 25.0f, "Variation > 25%");
}

static void test_compression_6_cylinder(void)
{
    printf("\n--- Compression: 6 cylinders ---\n");

    compression_config_t cfg = {
        .num_cylinders = 6,
        .firing_order = {1, 5, 3, 6, 2, 4},
        .pass_threshold_pct = 85.0f,
        .cranks_to_average = 2,
    };
    compression_init(&cfg);

    float amps[6] = {1000.0f, 950.0f, 980.0f, 1000.0f, 960.0f, 970.0f};
    int16_t waveform[6000];
    generate_cranking_waveform(waveform, 6000, 6, 2, amps, 100.0f);

    compression_result_t res;
    compression_analyze(waveform, 6000, 10000.0f, &res);

    ASSERT_TRUE(res.valid, "Result is valid");
    ASSERT_TRUE(res.num_cylinders == 6, "6 cylinders reported");

    /* All should pass since weakest is 950/1000 = 95% > 85% threshold */
    for (int i = 0; i < 6; i++) {
        char msg[64];
        snprintf(msg, sizeof(msg), "Cyl %d PASS (all healthy)", i);
        ASSERT_TRUE(res.pass[i], msg);
    }
}

static void test_compression_peak_detection(void)
{
    printf("\n--- Compression: peak detection with noise ---\n");

    compression_config_t cfg = {
        .num_cylinders = 4,
        .firing_order = {1, 3, 4, 2},
        .pass_threshold_pct = 85.0f,
        .cranks_to_average = 1,
    };
    compression_init(&cfg);

    /* Create 4 clean peaks separated by noise */
    int16_t samples[2000];
    memset(samples, 0, sizeof(samples));
    /* Add baseline noise */
    for (int i = 0; i < 2000; i++) {
        samples[i] = 50 + (int16_t)((i * 7) % 30); /* Small pseudo-noise */
    }
    /* Add 4 clear peaks */
    samples[250]  = 800;
    samples[251]  = 900;
    samples[252]  = 800;
    samples[750]  = 850;
    samples[751]  = 950;
    samples[752]  = 850;
    samples[1250] = 800;
    samples[1251] = 880;
    samples[1252] = 800;
    samples[1750] = 820;
    samples[1751] = 920;
    samples[1752] = 820;

    uint16_t peak_idx[16];
    uint16_t count = compression_find_peaks(samples, 2000, peak_idx, 16, 200);

    ASSERT_TRUE(count == 4, "Found 4 peaks");
    if (count == 4) {
        ASSERT_NEAR(peak_idx[0], 251, 5, "Peak 0 near 251");
        ASSERT_NEAR(peak_idx[1], 751, 5, "Peak 1 near 751");
        ASSERT_NEAR(peak_idx[2], 1251, 5, "Peak 2 near 1251");
        ASSERT_NEAR(peak_idx[3], 1751, 5, "Peak 3 near 1751");
    }
}

static void test_compression_averaging(void)
{
    printf("\n--- Compression: 3-cycle averaging stability ---\n");

    compression_config_t cfg = {
        .num_cylinders = 4,
        .firing_order = {1, 3, 4, 2},
        .pass_threshold_pct = 85.0f,
        .cranks_to_average = 3,
    };
    compression_init(&cfg);

    /* Slight variations between cycles, but consistent per cylinder */
    float amps[4] = {1000.0f, 900.0f, 950.0f, 980.0f};
    int16_t waveform[8000];
    generate_cranking_waveform(waveform, 8000, 4, 3, amps, 100.0f);

    compression_result_t res;
    compression_analyze(waveform, 8000, 10000.0f, &res);

    ASSERT_TRUE(res.valid, "Result is valid");
    ASSERT_TRUE(res.cranks_analyzed >= 2, "Multiple cycles analyzed");

    /* Cyl 1 should be weakest (900 amplitude) */
    ASSERT_TRUE(res.weakest_cylinder == 1, "Weakest = cyl 1 (lowest amp)");

    /* All should still pass since 900/1000 = 90% > 85% */
    for (int i = 0; i < 4; i++) {
        char msg[64];
        snprintf(msg, sizeof(msg), "Cyl %d PASS (within threshold)", i);
        ASSERT_TRUE(res.pass[i], msg);
    }
}

/* ======================================================================= */

int main(void)
{
    printf("=== FNIRSI 2C53T Automotive Diagnostics Tests ===\n");

    /* Compression tests */
    test_compression_equal_cylinders();
    test_compression_weak_cylinder();
    test_compression_6_cylinder();
    test_compression_peak_detection();
    test_compression_averaging();

    /* Alternator tests */

    printf("\n=== Results: %d/%d passed, %d failed ===\n",
           tests_passed, tests_run, tests_failed);

    return tests_failed > 0 ? 1 : 0;
}
