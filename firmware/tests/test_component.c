/*
 * test_component.c — Unit tests for component tester module
 *
 * Build:
 *   gcc -o tests/test_component tests/test_component.c \
 *       src/tasks/component_test.c -lm -Isrc/tasks
 *
 * Run:
 *   ./tests/test_component
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "component_test.h"

#define ADC_SCALE (3.3f / 32768.0f)

static int tests_run = 0;
static int tests_passed = 0;
static int tests_failed = 0;

#define TEST(name) \
    do { \
        tests_run++; \
        printf("  [%d] %s ... ", tests_run, name); \
    } while (0)

#define PASS() \
    do { \
        tests_passed++; \
        printf("PASS\n"); \
    } while (0)

#define FAIL(msg) \
    do { \
        tests_failed++; \
        printf("FAIL: %s\n", msg); \
    } while (0)

#define ASSERT(cond, msg) \
    do { \
        if (!(cond)) { FAIL(msg); return; } \
    } while (0)

/* Helper: generate constant sample arrays for a known V and I */
static void make_constant_samples(int16_t *v_buf, int16_t *i_buf,
                                  uint16_t n, float volts, float amps)
{
    int16_t v_raw = (int16_t)(volts / ADC_SCALE);
    int16_t i_raw = (int16_t)(amps / ADC_SCALE);
    for (uint16_t i = 0; i < n; i++) {
        v_buf[i] = v_raw;
        i_buf[i] = i_raw;
    }
}

/* Helper: generate a charging RC curve for capacitor testing */
static void make_rc_charge_samples(int16_t *v_buf, int16_t *i_buf,
                                   uint16_t n, float sample_rate,
                                   float v_max, float tau)
{
    for (uint16_t i = 0; i < n; i++) {
        float t = (float)i / sample_rate;
        float v = v_max * (1.0f - expf(-t / tau));
        float current = (v_max / 1000.0f) * expf(-t / tau); /* I = V/R * e^(-t/tau) */
        v_buf[i] = (int16_t)(v / ADC_SCALE);
        i_buf[i] = (int16_t)(current / ADC_SCALE);
    }
}

/* ------------------------------------------------------------------ */
/* Test 1: Resistor 4.7K ±5%, measured 4.65K → PASS                   */
/* Uses comp_test_resistor() convenience function for exact values     */
/* ------------------------------------------------------------------ */
static void test_resistor_pass(void)
{
    TEST("Resistor 4.7K +/-5%, measured 4.65K -> PASS");

    bool pass = comp_test_resistor(4650.0f, 4700.0f, 5.0f);
    ASSERT(pass == true, "4650 should be within 5% of 4700");

    /* Also test via comp_test_measure with ADC-friendly values.
     * Use R=100 ohm (V=1.0V, I=0.01V → both have many ADC LSBs).
     * nominal=100, tolerance=5%, measured should be ~100 → PASS */
    comp_test_config_t cfg = {
        .type = COMP_RESISTOR,
        .nominal_ohms = 100.0f,
        .tolerance_pct = 5.0f,
    };
    comp_test_init();
    comp_test_set_config(&cfg);

    int16_t v[64], c[64];
    make_constant_samples(v, c, 64, 1.0f, 0.01f);

    comp_test_result_t result;
    comp_test_measure(v, c, 64, 1000.0f, &result);
    ASSERT(result.status == COMP_RESULT_PASS, "100 ohm measure should PASS");
    ASSERT(result.is_pass == true, "expected is_pass=true");
    PASS();
}

/* ------------------------------------------------------------------ */
/* Test 2: Resistor 4.7K ±5%, measured 5.1K → FAIL (8.5% off)         */
/* ------------------------------------------------------------------ */
static void test_resistor_fail(void)
{
    TEST("Resistor 4.7K +/-5%, measured 5.1K -> FAIL");

    bool pass = comp_test_resistor(5100.0f, 4700.0f, 5.0f);
    ASSERT(pass == false, "5100 should NOT be within 5% of 4700");

    /* Also test via comp_test_measure: nominal=100±5%, measure ~115 → FAIL */
    comp_test_config_t cfg = {
        .type = COMP_RESISTOR,
        .nominal_ohms = 100.0f,
        .tolerance_pct = 5.0f,
    };
    comp_test_init();
    comp_test_set_config(&cfg);

    /* R = V/I = 1.15/0.01 = 115 ohms (15% off from 100) */
    int16_t v[64], c[64];
    make_constant_samples(v, c, 64, 1.15f, 0.01f);

    comp_test_result_t result;
    comp_test_measure(v, c, 64, 1000.0f, &result);
    ASSERT(result.status == COMP_RESULT_FAIL, "115 ohm vs 100 nominal should FAIL");
    ASSERT(result.is_pass == false, "expected is_pass=false");
    PASS();
}

/* ------------------------------------------------------------------ */
/* Test 3: Resistor 4.7K ±5%, measured exactly 4.7K → PASS (0% dev)   */
/* ------------------------------------------------------------------ */
static void test_resistor_exact(void)
{
    TEST("Resistor 4.7K +/-5%, measured exactly 4.7K -> PASS");

    bool pass = comp_test_resistor(4700.0f, 4700.0f, 5.0f);
    ASSERT(pass == true, "4700 should be within 5% of 4700 (0% deviation)");

    /* Also verify deviation is 0 via measure path with R=100 exactly */
    comp_test_config_t cfg = {
        .type = COMP_RESISTOR,
        .nominal_ohms = 100.0f,
        .tolerance_pct = 5.0f,
    };
    comp_test_init();
    comp_test_set_config(&cfg);

    int16_t v[64], c[64];
    make_constant_samples(v, c, 64, 1.0f, 0.01f);

    comp_test_result_t result;
    comp_test_measure(v, c, 64, 1000.0f, &result);
    ASSERT(result.status == COMP_RESULT_PASS, "exact match should PASS");
    ASSERT(result.deviation_pct < 2.0f, "deviation should be near 0%");
    PASS();
}

/* ------------------------------------------------------------------ */
/* Test 4: Continuity: 10 ohms → PASS, 100 ohms → FAIL                */
/* ------------------------------------------------------------------ */
static void test_continuity(void)
{
    TEST("Continuity: 10 ohms -> PASS, 100 ohms -> FAIL");

    comp_test_config_t cfg = { .type = COMP_CONTINUITY };
    comp_test_init();
    comp_test_set_config(&cfg);

    /* 10 ohms: V=0.01V, I=0.001A → R=10 */
    int16_t v[64], c[64];
    make_constant_samples(v, c, 64, 0.01f, 0.001f);

    comp_test_result_t result;
    comp_test_measure(v, c, 64, 1000.0f, &result);

    ASSERT(result.is_pass == true, "10 ohm should be continuity PASS");

    /* 100 ohms: V=0.1V, I=0.001A → R=100 */
    make_constant_samples(v, c, 64, 0.1f, 0.001f);
    comp_test_measure(v, c, 64, 1000.0f, &result);

    ASSERT(result.is_pass == false, "100 ohm should be continuity FAIL");
    PASS();
}

/* ------------------------------------------------------------------ */
/* Test 5: Diode Vf=0.65V → silicon, Vf=0.25V → Schottky             */
/* ------------------------------------------------------------------ */
static void test_diode(void)
{
    TEST("Diode: Vf=0.65V silicon, Vf=0.25V Schottky");

    comp_test_config_t cfg = {
        .type = COMP_DIODE,
        .max_vf = 3.5f,
    };
    comp_test_init();
    comp_test_set_config(&cfg);

    /* Silicon: 0.65V */
    int16_t v[64], c[64];
    make_constant_samples(v, c, 64, 0.65f, 0.0f);

    comp_test_result_t result;
    comp_test_measure(v, c, 64, 1000.0f, &result);

    ASSERT(result.status == COMP_RESULT_PASS, "silicon diode should PASS");
    ASSERT(result.measured_vf > 0.6f && result.measured_vf < 0.7f,
           "silicon Vf should be ~0.65V");

    /* Schottky: 0.25V */
    make_constant_samples(v, c, 64, 0.25f, 0.0f);
    comp_test_measure(v, c, 64, 1000.0f, &result);

    ASSERT(result.status == COMP_RESULT_PASS, "Schottky diode should PASS");
    ASSERT(result.measured_vf > 0.2f && result.measured_vf < 0.3f,
           "Schottky Vf should be ~0.25V");
    PASS();
}

/* ------------------------------------------------------------------ */
/* Test 6: Open circuit → OPEN status                                  */
/* ------------------------------------------------------------------ */
static void test_open_circuit(void)
{
    TEST("Open circuit detection -> OPEN");

    comp_test_config_t cfg = {
        .type = COMP_RESISTOR,
        .nominal_ohms = 4700.0f,
        .tolerance_pct = 5.0f,
    };
    comp_test_init();
    comp_test_set_config(&cfg);

    /* Zero current = open circuit */
    int16_t v[64], c[64];
    make_constant_samples(v, c, 64, 1.0f, 0.0f);

    comp_test_result_t result;
    comp_test_measure(v, c, 64, 1000.0f, &result);

    ASSERT(result.status == COMP_RESULT_OPEN, "expected OPEN status");
    ASSERT(result.is_pass == false, "open circuit should not pass");
    PASS();
}

/* ------------------------------------------------------------------ */
/* Test 7: Short circuit → SHORT status                                */
/* ------------------------------------------------------------------ */
static void test_short_circuit(void)
{
    TEST("Short circuit detection -> SHORT");

    comp_test_config_t cfg = {
        .type = COMP_RESISTOR,
        .nominal_ohms = 4700.0f,
        .tolerance_pct = 5.0f,
    };
    comp_test_init();
    comp_test_set_config(&cfg);

    /* Very low R: V=0.0001V, I=1.0A → R=0.0001 */
    int16_t v[64], c[64];
    make_constant_samples(v, c, 64, 0.0001f, 1.0f);

    comp_test_result_t result;
    comp_test_measure(v, c, 64, 1000.0f, &result);

    ASSERT(result.status == COMP_RESULT_SHORT, "expected SHORT status");
    ASSERT(result.is_pass == false, "short circuit should not pass");
    PASS();
}

/* ------------------------------------------------------------------ */
/* Test 8: Color bands: 4700 → "Yel-Vio-Red", 10000 → "Brn-Blk-Org"  */
/* ------------------------------------------------------------------ */
static void test_color_bands(void)
{
    TEST("Color bands: 4700 -> Yel-Vio-Red, 10000 -> Brn-Blk-Org");

    const char *bands;

    bands = comp_test_resistor_bands(4700.0f);
    ASSERT(strcmp(bands, "Yel-Vio-Red") == 0,
           "4700 should be Yel-Vio-Red");

    bands = comp_test_resistor_bands(10000.0f);
    ASSERT(strcmp(bands, "Brn-Blk-Org") == 0,
           "10000 should be Brn-Blk-Org");

    PASS();
}

/* ------------------------------------------------------------------ */
/* Test 9: Capacitor: known tau / known R → correct C                  */
/* ------------------------------------------------------------------ */
static void test_capacitor(void)
{
    TEST("Capacitor: known tau/R -> correct C");

    comp_test_config_t cfg = {
        .type = COMP_CAPACITOR,
        .nominal_farads = 0.0f, /* no nominal — just measure */
    };
    comp_test_init();
    comp_test_set_config(&cfg);

    /* RC = 1000 * 1e-6 = 1ms tau, sample at 100kHz */
    float tau = 0.001f;    /* 1ms */
    float sr = 100000.0f;  /* 100kHz */
    uint16_t n = 512;
    int16_t v[512], c[512];
    make_rc_charge_samples(v, c, n, sr, 3.0f, tau);

    comp_test_result_t result;
    comp_test_measure(v, c, n, sr, &result);

    /* Expected C = tau / R_test = 0.001 / 1000 = 1e-6 = 1µF */
    float expected_c = 1e-6f;
    float error_pct = fabsf(result.measured_farads - expected_c) / expected_c * 100.0f;

    ASSERT(result.status == COMP_RESULT_PASS, "capacitor measurement should pass");
    ASSERT(error_pct < 5.0f, "capacitance should be within 5% of 1uF");
    PASS();
}

/* ------------------------------------------------------------------ */
/* Test 10: every part measured on a 2C53T is in the band of its kind  */
/* ------------------------------------------------------------------ */

/* Volts across each part at each current, read from the records of
 * github.com/Metalaria/fnirsi-2c53t-link (issue #135): one 2C53T, its
 * generator through 330.62 ohm, 9.900 kohm or 995.9 ohm, each resistor
 * read with a Brymen BM869s. 0 where the sweep does not reach the current. */
typedef struct {
    const char *part;
    diode_family_t family;
    float vf[7];              /* at 50, 100, 200, 500 uA, 1, 2, 5 mA */
} measured_part_t;

static const float measured_amps[7] = {
    50e-6f, 100e-6f, 200e-6f, 500e-6f, 1e-3f, 2e-3f, 5e-3f
};

static const measured_part_t measured_parts[] = {
    {"1N5819",                 DIODE_FAMILY_SCHOTTKY,  {0.110f, 0.129f, 0.150f, 0.183f, 0.215f, 0.265f, 0.363f}},
    {"1N5817",                 DIODE_FAMILY_SCHOTTKY,  {0.118f, 0.144f, 0.168f, 0.203f, 0.232f, 0.263f, 0.324f}},
    {"BAT85",                  DIODE_FAMILY_SCHOTTKY,  {0.180f, 0.204f, 0.232f, 0.259f, 0.281f, 0.308f, 0.370f}},
    {"UF4007",                 DIODE_FAMILY_SILICON,   {0.406f, 0.432f, 0.469f, 0.527f, 0.564f, 0.596f, 0.647f}},
    {"1N4729A forward",        DIODE_FAMILY_SILICON,   {0.596f, 0.630f, 0.646f, 0.659f, 0.692f, 0.726f, 0.786f}},
    {"1N4727A forward",        DIODE_FAMILY_SILICON,   {0.455f, 0.613f, 0.656f, 0.695f, 0.721f, 0.758f, 0.838f}},
    {"1N4148",                 DIODE_FAMILY_SILICON,   {0.437f, 0.469f, 0.492f, 0.575f, 0.623f, 0.637f, 0}},
    {"1N4007",                 DIODE_FAMILY_SILICON,   {0.447f, 0.466f, 0.492f, 0.562f, 0.616f, 0.630f, 0}},
    {"1N5408",                 DIODE_FAMILY_SILICON,   {0.412f, 0.444f, 0.472f, 0.514f, 0.569f, 0.628f, 0}},
    {"6A6",                    DIODE_FAMILY_SILICON,   {0.373f, 0.400f, 0.428f, 0.464f, 0.495f, 0.547f, 0}},
    {"BC547B, B joined to C",  DIODE_FAMILY_SILICON,   {0.579f, 0.609f, 0.620f, 0.631f, 0.635f, 0.650f, 0}},
    {"BC517, B joined to C",   DIODE_FAMILY_DOUBLE,    {0.989f, 1.024f, 1.070f, 1.099f, 1.130f, 0, 0}},
    {"red LED",                DIODE_FAMILY_LED_RED,   {1.620f, 1.703f, 1.753f, 1.823f, 1.858f, 1.910f, 0}},
    {"yellow LED",             DIODE_FAMILY_LED_RED,   {1.757f, 1.793f, 1.837f, 1.865f, 1.873f, 1.928f, 0}},
    {"green LED",              DIODE_FAMILY_LED_BLUE,  {2.126f, 2.166f, 2.208f, 2.417f, 2.481f, 0, 0}},
    {"green LED, 9.9 kohm",    DIODE_FAMILY_LED_BLUE,  {2.152f, 0, 0, 0, 0, 0, 0}},
    {"white LED",              DIODE_FAMILY_LED_BLUE,  {2.572f, 2.628f, 2.817f, 0, 0, 0, 0}},
    {"white LED, 9.9 kohm",    DIODE_FAMILY_LED_BLUE,  {2.504f, 0, 0, 0, 0, 0, 0}},
    {"blue LED",               DIODE_FAMILY_LED_BLUE,  {2.443f, 2.466f, 2.489f, 2.562f, 0, 0, 0}},
    {"blue LED, 9.9 kohm",     DIODE_FAMILY_LED_BLUE,  {2.430f, 0, 0, 0, 0, 0, 0}},
};

#define MEASURED_PARTS (sizeof(measured_parts) / sizeof(measured_parts[0]))

static void test_diode_family_measured_parts(void)
{
    TEST("Diode family: 20 measured parts, each in its band at every current");

    int readings = 0;
    for (size_t p = 0; p < MEASURED_PARTS; p++) {
        for (int k = 0; k < 7; k++) {
            float vf = measured_parts[p].vf[k];
            if (vf == 0.0f) continue;
            readings++;
            diode_family_t got = comp_test_diode_family(vf, measured_amps[k]);
            if (got != measured_parts[p].family) {
                char msg[96];
                snprintf(msg, sizeof(msg), "%s at %.0f uA, %.3f V: %s", measured_parts[p].part,
                         (double)(measured_amps[k] * 1e6f), (double)vf, comp_test_diode_family_name(got));
                FAIL(msg);
                return;
            }
        }
    }
    ASSERT(readings == 104, "the table should hold 104 readings");
    PASS();
}

/* ------------------------------------------------------------------ */
/* Test 11: the bands are the envelope of those readings, no wider     */
/* ------------------------------------------------------------------ */
static void test_diode_family_bands_are_the_envelope(void)
{
    TEST("Diode family: each band ends where its parts do, margin allowed");

    for (int family = DIODE_FAMILY_SCHOTTKY; family < DIODE_FAMILY_COUNT; family++) {
        for (int k = 0; k < 7; k++) {
            float low = 0.0f, high = 0.0f;
            for (size_t p = 0; p < MEASURED_PARTS; p++) {
                float vf = measured_parts[p].vf[k];
                if ((int)measured_parts[p].family != family || vf == 0.0f) continue;
                if (high == 0.0f || vf < low) low = vf;
                if (vf > high) high = vf;
            }
            char msg[96];
            snprintf(msg, sizeof(msg), "%s at %.0f uA, band %.3f to %.3f V",
                     comp_test_diode_family_name((diode_family_t)family), (double)(measured_amps[k] * 1e6f), (double)low, (double)high);
            if (high == 0.0f) {
                /* no part of the family at this current: nothing at all is of it there */
                for (float vf = 0.05f; vf < 3.5f; vf += 0.01f) {
                    ASSERT((int)comp_test_diode_family(vf, measured_amps[k]) != family, msg);
                }
                continue;
            }
            ASSERT((int)comp_test_diode_family(low - DIODE_BAND_MARGIN + 0.004f, measured_amps[k]) == family, msg);
            ASSERT((int)comp_test_diode_family(high + DIODE_BAND_MARGIN - 0.004f, measured_amps[k]) == family, msg);
            ASSERT(comp_test_diode_family(low - DIODE_BAND_MARGIN - 0.004f, measured_amps[k]) == DIODE_FAMILY_UNKNOWN, msg);
            ASSERT(comp_test_diode_family(high + DIODE_BAND_MARGIN + 0.004f, measured_amps[k]) == DIODE_FAMILY_UNKNOWN, msg);
        }
    }
    PASS();
}

/* ------------------------------------------------------------------ */
/* Test 12: between the bands, and past them, nothing is named         */
/* ------------------------------------------------------------------ */
static void test_diode_family_unknown_between_bands(void)
{
    TEST("Diode family: unknown between two bands, not the nearest family");

    /* At 1 mA the bands are 0.215-0.281, 0.495-0.721, 1.130, 1.858-1.873 and 2.481 V */
    ASSERT(comp_test_diode_family(0.15f, 1e-3f) == DIODE_FAMILY_UNKNOWN, "0.15 V at 1 mA, under the Schottkys");
    ASSERT(comp_test_diode_family(0.32f, 1e-3f) == DIODE_FAMILY_UNKNOWN, "0.32 V at 1 mA, 0.04 V over the Schottkys");
    ASSERT(comp_test_diode_family(0.40f, 1e-3f) == DIODE_FAMILY_UNKNOWN, "0.40 V at 1 mA, between Schottky and silicon");
    ASSERT(comp_test_diode_family(0.46f, 1e-3f) == DIODE_FAMILY_UNKNOWN, "0.46 V at 1 mA, 0.035 V under silicon");
    ASSERT(comp_test_diode_family(0.90f, 1e-3f) == DIODE_FAMILY_UNKNOWN, "0.90 V at 1 mA, between silicon and two junctions");
    ASSERT(comp_test_diode_family(1.50f, 1e-3f) == DIODE_FAMILY_UNKNOWN, "1.50 V at 1 mA, between two junctions and LEDs");
    ASSERT(comp_test_diode_family(1.80f, 1e-3f) == DIODE_FAMILY_UNKNOWN, "1.80 V at 1 mA, 0.06 V under the red LED");
    ASSERT(comp_test_diode_family(2.10f, 1e-3f) == DIODE_FAMILY_UNKNOWN, "2.10 V at 1 mA, between the two rows of LEDs");
    ASSERT(comp_test_diode_family(2.70f, 1e-3f) == DIODE_FAMILY_UNKNOWN, "2.70 V at 1 mA, over the green LED");
    ASSERT(comp_test_diode_family(4.00f, 1e-3f) == DIODE_FAMILY_UNKNOWN, "4.00 V at 1 mA");

    /* A family that was not read at a current is not named there */
    ASSERT(comp_test_diode_family(2.60f, 2e-3f) == DIODE_FAMILY_UNKNOWN, "no LED of the last row was read at 2 mA");
    ASSERT(comp_test_diode_family(2.50f, 1.5e-3f) == DIODE_FAMILY_UNKNOWN, "nor between 1 and 2 mA");
    ASSERT(comp_test_diode_family(1.15f, 2e-3f) == DIODE_FAMILY_UNKNOWN, "two junctions were not read at 2 mA");
    ASSERT(comp_test_diode_family(1.95f, 5e-3f) == DIODE_FAMILY_UNKNOWN, "no LED was read at 5 mA");
    ASSERT(comp_test_diode_family(2.481f, 1e-3f) == DIODE_FAMILY_LED_BLUE, "the green LED's own 1 mA, the last column of its row");
    ASSERT(comp_test_diode_family(0.70f, 5e-3f) == DIODE_FAMILY_SILICON, "silicon was read at 5 mA: 0.647 to 0.838 V");

    /* Past a family's last column no voltage at all is of it: between 1 and
     * 2 mA nothing is two junctions or of the last row, and between 2 and
     * 5 mA nothing is an LED */
    for (float vf = 0.02f; vf < 4.0f; vf += 0.005f) {
        diode_family_t at_1m5 = comp_test_diode_family(vf, 1.5e-3f);
        diode_family_t at_3m = comp_test_diode_family(vf, 3e-3f);
        ASSERT(at_1m5 != DIODE_FAMILY_DOUBLE && at_1m5 != DIODE_FAMILY_LED_BLUE, "at 1.5 mA");
        ASSERT(at_3m != DIODE_FAMILY_DOUBLE && at_3m != DIODE_FAMILY_LED_RED && at_3m != DIODE_FAMILY_LED_BLUE, "at 3 mA");
    }
    ASSERT(comp_test_diode_family(1.92f, 1.5e-3f) == DIODE_FAMILY_LED_RED, "the red row is read to 2 mA");
    PASS();
}

/* ------------------------------------------------------------------ */
/* Test 13: between two columns the band's edges are on a line         */
/* ------------------------------------------------------------------ */
static void test_diode_family_between_columns(void)
{
    TEST("Diode family: between 100 and 200 uA the edges are half way");

    /* Schottky: 0.129-0.204 V at 100 uA, 0.150-0.232 V at 200 uA. At their
     * geometric mean, 141.4 uA, the band is 0.1395 to 0.218 V. */
    float amps = 141.42e-6f;
    ASSERT(comp_test_diode_family(0.1395f - DIODE_BAND_MARGIN + 0.004f, amps) == DIODE_FAMILY_SCHOTTKY, "just inside the low edge");
    ASSERT(comp_test_diode_family(0.1395f - DIODE_BAND_MARGIN - 0.004f, amps) == DIODE_FAMILY_UNKNOWN, "just under it");
    ASSERT(comp_test_diode_family(0.2180f + DIODE_BAND_MARGIN - 0.004f, amps) == DIODE_FAMILY_SCHOTTKY, "just inside the high edge");
    ASSERT(comp_test_diode_family(0.2180f + DIODE_BAND_MARGIN + 0.004f, amps) == DIODE_FAMILY_UNKNOWN, "just over it");

    /* The last row's low edge is 2.208 V at 200 uA and 2.417 V at 500 uA. At
     * 316.2 uA, half way in the logarithm, it is 2.3125 V; half way in the
     * current itself would be 350 uA. */
    amps = 316.23e-6f;
    ASSERT(comp_test_diode_family(2.3125f - DIODE_BAND_MARGIN + 0.004f, amps) == DIODE_FAMILY_LED_BLUE, "just inside, at 316 uA");
    ASSERT(comp_test_diode_family(2.3125f - DIODE_BAND_MARGIN - 0.004f, amps) == DIODE_FAMILY_UNKNOWN, "just under, at 316 uA");
    PASS();
}

/* ------------------------------------------------------------------ */
/* Test 14: what it does not name at all                               */
/* ------------------------------------------------------------------ */
static void test_diode_family_unknown(void)
{
    TEST("Diode family: short, open, currents outside 50 uA..5 mA, NaN");

    ASSERT(comp_test_diode_family(0.005f, 1e-3f) == DIODE_FAMILY_UNKNOWN, "what measure_diode calls a short");
    ASSERT(comp_test_diode_family(0.0f, 50e-6f) == DIODE_FAMILY_UNKNOWN, "0 V at 50 uA");
    ASSERT(comp_test_diode_family(-0.65f, 1e-3f) == DIODE_FAMILY_UNKNOWN, "a negative voltage");
    ASSERT(comp_test_diode_family(5.1f, 1e-3f) == DIODE_FAMILY_UNKNOWN, "what measure_diode calls open");
    ASSERT(comp_test_diode_family(0.60f, 49e-6f) == DIODE_FAMILY_UNKNOWN, "under 50 uA");
    ASSERT(comp_test_diode_family(0.70f, 5.1e-3f) == DIODE_FAMILY_UNKNOWN, "over 5 mA");
    ASSERT(comp_test_diode_family(0.65f, 0.0f) == DIODE_FAMILY_UNKNOWN, "no current");
    ASSERT(comp_test_diode_family(0.65f, -1e-3f) == DIODE_FAMILY_UNKNOWN, "a negative current");
    ASSERT(comp_test_diode_family(NAN, 1e-3f) == DIODE_FAMILY_UNKNOWN, "NaN volts");
    ASSERT(comp_test_diode_family(0.65f, NAN) == DIODE_FAMILY_UNKNOWN, "NaN amperes");
    ASSERT(comp_test_diode_family(0.50f, DIODE_FAMILY_MIN_AMPS) == DIODE_FAMILY_SILICON, "50 uA itself");
    ASSERT(comp_test_diode_family(0.70f, DIODE_FAMILY_MAX_AMPS) == DIODE_FAMILY_SILICON, "5 mA itself");
    PASS();
}

/* ------------------------------------------------------------------ */
/* Test 15: a low zener read in reverse                                */
/* ------------------------------------------------------------------ */
static void test_diode_family_zener_reversed(void)
{
    TEST("Diode family: 3 V and 3.6 V zeners in reverse, current by current");

    /* A 1N4727A (3 V) and a 1N4729A (3.6 V) in reverse, as measured. They
     * are in no band at most currents and in the last row's at three. */
    static const float z27[5] = {1.105f, 1.477f, 1.905f, 2.146f, 2.463f};      /* 50 uA to 1 mA */
    static const float z29[4] = {1.970f, 2.072f, 2.221f, 2.527f};              /* 50 to 500 uA */
    static const diode_family_t want27[5] = {DIODE_FAMILY_UNKNOWN, DIODE_FAMILY_UNKNOWN, DIODE_FAMILY_UNKNOWN,
                                             DIODE_FAMILY_UNKNOWN, DIODE_FAMILY_LED_BLUE};
    static const diode_family_t want29[4] = {DIODE_FAMILY_UNKNOWN, DIODE_FAMILY_UNKNOWN, DIODE_FAMILY_LED_BLUE,
                                             DIODE_FAMILY_LED_BLUE};
    for (int k = 0; k < 5; k++) {
        ASSERT(comp_test_diode_family(z27[k], measured_amps[k]) == want27[k], "1N4727A reversed");
    }
    for (int k = 0; k < 4; k++) {
        ASSERT(comp_test_diode_family(z29[k], measured_amps[k]) == want29[k], "1N4729A reversed");
    }
    /* The same two, forward, are silicon junctions: that is what tells them */
    ASSERT(comp_test_diode_family(0.721f, 1e-3f) == DIODE_FAMILY_SILICON, "1N4727A forward");
    ASSERT(comp_test_diode_family(0.659f, 500e-6f) == DIODE_FAMILY_SILICON, "1N4729A forward");
    PASS();
}

/* ------------------------------------------------------------------ */
/* Test 16: a name for every family                                    */
/* Test 14: a name for every family                                    */
/* ------------------------------------------------------------------ */
static void test_diode_family_names(void)
{
    TEST("Diode family: a name for each, no two alike, at most 15 chars");

    for (int a = 0; a < DIODE_FAMILY_COUNT; a++) {
        const char *name = comp_test_diode_family_name((diode_family_t)a);
        ASSERT(name != NULL && name[0] != '\0' && strlen(name) <= 15, "each family has a short name");
        for (int b = 0; b < a; b++) {
            ASSERT(strcmp(name, comp_test_diode_family_name((diode_family_t)b)) != 0, "no two names alike");
        }
    }
    ASSERT(strcmp(comp_test_diode_family_name(DIODE_FAMILY_UNKNOWN), "---") == 0, "unknown is ---");
    ASSERT(strcmp(comp_test_diode_family_name(DIODE_FAMILY_COUNT), "---") == 0, "out of range is ---");
    PASS();
}

/* ------------------------------------------------------------------ */
/* Test runner                                                         */
/* ------------------------------------------------------------------ */
int main(void)
{
    printf("Component Tester - Unit Tests\n");
    printf("========================================\n");

    test_resistor_pass();
    test_resistor_fail();
    test_resistor_exact();
    test_continuity();
    test_diode();
    test_open_circuit();
    test_short_circuit();
    test_color_bands();
    test_capacitor();
    test_diode_family_measured_parts();
    test_diode_family_bands_are_the_envelope();
    test_diode_family_unknown_between_bands();
    test_diode_family_between_columns();
    test_diode_family_unknown();
    test_diode_family_zener_reversed();
    test_diode_family_names();

    printf("========================================\n");
    printf("Results: %d/%d passed, %d failed\n",
           tests_passed, tests_run, tests_failed);

    return tests_failed > 0 ? 1 : 0;
}
