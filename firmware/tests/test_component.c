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
/* Test 10: every part measured on a 2C53T is in the row of its kind   */
/* ------------------------------------------------------------------ */

/* Volts across each part at each current, as measured on one unit: the
 * table of issue #135, and the 1N4148, 1N5408, 6A6, BC547B, BC517 and BC516
 * of earlier captures of the same kind (fnirsi-2c53t-link,
 * sessions/2026-12-02_junctions and 2026-12-11_transistors). 0 where there
 * is no reading at that current. */
typedef struct {
    const char *part;
    diode_family_t family;
    float vf[7];              /* at 50, 100, 200, 500 uA, 1, 2, 5 mA */
} measured_part_t;

static const float measured_amps[7] = {
    50e-6f, 100e-6f, 200e-6f, 500e-6f, 1e-3f, 2e-3f, 5e-3f
};

static const measured_part_t measured_parts[] = {
    {"1N5819",           DIODE_FAMILY_SCHOTTKY, {0.110f, 0.129f, 0.150f, 0.183f, 0.215f, 0, 0}},
    {"1N5817",           DIODE_FAMILY_SCHOTTKY, {0.118f, 0.144f, 0.168f, 0.203f, 0.232f, 0.263f, 0.324f}},
    {"BAT85",            DIODE_FAMILY_SCHOTTKY, {0.180f, 0.204f, 0.232f, 0.259f, 0.281f, 0.308f, 0.370f}},
    {"UF4007",           DIODE_FAMILY_SILICON,  {0.406f, 0.432f, 0.469f, 0.527f, 0.564f, 0.596f, 0.647f}},
    {"1N4729A forward",  DIODE_FAMILY_SILICON,  {0.596f, 0.630f, 0.646f, 0.659f, 0.692f, 0, 0}},
    {"1N4727A forward",  DIODE_FAMILY_SILICON,  {0.455f, 0.613f, 0.656f, 0.695f, 0.721f, 0, 0}},
    {"1N4148",           DIODE_FAMILY_SILICON,  {0, 0.469f, 0, 0.575f, 0.623f, 0.637f, 0}},
    {"1N5408",           DIODE_FAMILY_SILICON,  {0, 0.444f, 0, 0.514f, 0.569f, 0.628f, 0}},
    {"6A6",              DIODE_FAMILY_SILICON,  {0, 0.400f, 0, 0.464f, 0.495f, 0.547f, 0}},
    {"BC547B, B to C",   DIODE_FAMILY_SILICON,  {0, 0.609f, 0, 0.631f, 0.635f, 0.650f, 0}},
    {"BC517, B to C",    DIODE_FAMILY_DOUBLE,   {0, 1.024f, 0, 1.099f, 1.130f, 0, 0}},
    {"BC517, B-E alone", DIODE_FAMILY_DOUBLE,   {0, 0, 0, 1.273f, 0, 0, 0}},
    {"BC516, E-B alone", DIODE_FAMILY_DOUBLE,   {0, 0, 0, 1.257f, 0, 0, 0}},
    {"red LED",          DIODE_FAMILY_LED_RED,  {1.620f, 1.703f, 1.753f, 1.823f, 1.858f, 0, 0}},
    {"yellow LED",       DIODE_FAMILY_LED_RED,  {1.757f, 1.793f, 1.837f, 1.865f, 1.873f, 0, 0}},
    {"green LED",        DIODE_FAMILY_LED_BLUE, {2.126f, 2.166f, 2.208f, 2.417f, 2.481f, 0, 0}},
    {"green LED, 9k9",   DIODE_FAMILY_LED_BLUE, {2.152f, 0, 0, 0, 0, 0, 0}},
    {"white LED",        DIODE_FAMILY_LED_BLUE, {2.572f, 2.628f, 2.817f, 0, 0, 0, 0}},
    {"white LED, 9k9",   DIODE_FAMILY_LED_BLUE, {2.504f, 0, 0, 0, 0, 0, 0}},
    {"blue LED",         DIODE_FAMILY_LED_BLUE, {2.443f, 2.466f, 2.489f, 2.562f, 0, 0, 0}},
    {"blue LED, 9k9",    DIODE_FAMILY_LED_BLUE, {2.430f, 0, 0, 0, 0, 0, 0}},
};

static void test_diode_family_measured_parts(void)
{
    TEST("Diode family: 21 measured parts, each in its row at every current");

    int readings = 0;
    for (size_t p = 0; p < sizeof(measured_parts) / sizeof(measured_parts[0]); p++) {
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
    ASSERT(readings == 82, "the table should hold 82 readings");
    PASS();
}

/* ------------------------------------------------------------------ */
/* Test 11: the bounds, and how they come down with the current        */
/* ------------------------------------------------------------------ */
static void test_diode_family_bounds(void)
{
    TEST("Diode family: bounds at 1 mA, at 100 uA and from 1 to 5 mA");

    /* At 1 mA: 0.12, 0.42, 0.85, 1.45 and 2.30 V */
    ASSERT(comp_test_diode_family(0.11f, 1e-3f) == DIODE_FAMILY_UNKNOWN, "0.11 V at 1 mA is under every row");
    ASSERT(comp_test_diode_family(0.13f, 1e-3f) == DIODE_FAMILY_SCHOTTKY, "0.13 V at 1 mA");
    ASSERT(comp_test_diode_family(0.41f, 1e-3f) == DIODE_FAMILY_SCHOTTKY, "0.41 V at 1 mA");
    ASSERT(comp_test_diode_family(0.43f, 1e-3f) == DIODE_FAMILY_SILICON, "0.43 V at 1 mA");
    ASSERT(comp_test_diode_family(0.84f, 1e-3f) == DIODE_FAMILY_SILICON, "0.84 V at 1 mA");
    ASSERT(comp_test_diode_family(0.86f, 1e-3f) == DIODE_FAMILY_DOUBLE, "0.86 V at 1 mA");
    ASSERT(comp_test_diode_family(1.44f, 1e-3f) == DIODE_FAMILY_DOUBLE, "1.44 V at 1 mA");
    ASSERT(comp_test_diode_family(1.46f, 1e-3f) == DIODE_FAMILY_LED_RED, "1.46 V at 1 mA");
    ASSERT(comp_test_diode_family(2.29f, 1e-3f) == DIODE_FAMILY_LED_RED, "2.29 V at 1 mA");
    ASSERT(comp_test_diode_family(2.31f, 1e-3f) == DIODE_FAMILY_LED_BLUE, "2.31 V at 1 mA");

    /* A tenfold under: 0.02, 0.32, 0.75, 1.35 and, for the last, 2.02 V */
    ASSERT(comp_test_diode_family(0.015f, 100e-6f) == DIODE_FAMILY_UNKNOWN, "0.015 V at 100 uA is under every row");
    ASSERT(comp_test_diode_family(0.025f, 100e-6f) == DIODE_FAMILY_SCHOTTKY, "0.025 V at 100 uA");
    ASSERT(comp_test_diode_family(0.31f, 100e-6f) == DIODE_FAMILY_SCHOTTKY, "0.31 V at 100 uA");
    ASSERT(comp_test_diode_family(0.33f, 100e-6f) == DIODE_FAMILY_SILICON, "0.33 V at 100 uA");
    ASSERT(comp_test_diode_family(0.74f, 100e-6f) == DIODE_FAMILY_SILICON, "0.74 V at 100 uA");
    ASSERT(comp_test_diode_family(0.76f, 100e-6f) == DIODE_FAMILY_DOUBLE, "0.76 V at 100 uA");
    ASSERT(comp_test_diode_family(1.34f, 100e-6f) == DIODE_FAMILY_DOUBLE, "1.34 V at 100 uA");
    ASSERT(comp_test_diode_family(1.36f, 100e-6f) == DIODE_FAMILY_LED_RED, "1.36 V at 100 uA");
    ASSERT(comp_test_diode_family(2.01f, 100e-6f) == DIODE_FAMILY_LED_RED, "2.01 V at 100 uA");
    ASSERT(comp_test_diode_family(2.03f, 100e-6f) == DIODE_FAMILY_LED_BLUE, "2.03 V at 100 uA");

    /* From 1 to 5 mA the bounds are the ones of 1 mA */
    ASSERT(comp_test_diode_family(0.41f, 5e-3f) == DIODE_FAMILY_SCHOTTKY, "0.41 V at 5 mA");
    ASSERT(comp_test_diode_family(0.43f, 5e-3f) == DIODE_FAMILY_SILICON, "0.43 V at 5 mA");
    ASSERT(comp_test_diode_family(2.29f, 2e-3f) == DIODE_FAMILY_LED_RED, "2.29 V at 2 mA");
    ASSERT(comp_test_diode_family(2.31f, 2e-3f) == DIODE_FAMILY_LED_BLUE, "2.31 V at 2 mA");
    PASS();
}

/* ------------------------------------------------------------------ */
/* Test 12: what it does not name                                      */
/* ------------------------------------------------------------------ */
static void test_diode_family_unknown(void)
{
    TEST("Diode family: short, open, currents outside 50 uA..5 mA, NaN");

    ASSERT(comp_test_diode_family(0.005f, 1e-3f) == DIODE_FAMILY_UNKNOWN, "what measure_diode calls a short");
    ASSERT(comp_test_diode_family(0.0f, 50e-6f) == DIODE_FAMILY_UNKNOWN, "0 V at 50 uA");
    ASSERT(comp_test_diode_family(-0.65f, 1e-3f) == DIODE_FAMILY_UNKNOWN, "a negative voltage");
    ASSERT(comp_test_diode_family(5.1f, 1e-3f) == DIODE_FAMILY_UNKNOWN, "what measure_diode calls open");
    ASSERT(comp_test_diode_family(0.65f, 49e-6f) == DIODE_FAMILY_UNKNOWN, "under 50 uA");
    ASSERT(comp_test_diode_family(0.65f, 5.1e-3f) == DIODE_FAMILY_UNKNOWN, "over 5 mA");
    ASSERT(comp_test_diode_family(0.65f, 0.0f) == DIODE_FAMILY_UNKNOWN, "no current");
    ASSERT(comp_test_diode_family(0.65f, -1e-3f) == DIODE_FAMILY_UNKNOWN, "a negative current");
    ASSERT(comp_test_diode_family(NAN, 1e-3f) == DIODE_FAMILY_UNKNOWN, "NaN volts");
    ASSERT(comp_test_diode_family(0.65f, NAN) == DIODE_FAMILY_UNKNOWN, "NaN amperes");
    ASSERT(comp_test_diode_family(0.65f, DIODE_FAMILY_MIN_AMPS) == DIODE_FAMILY_SILICON, "50 uA itself");
    ASSERT(comp_test_diode_family(0.65f, DIODE_FAMILY_MAX_AMPS) == DIODE_FAMILY_SILICON, "5 mA itself");
    PASS();
}

/* ------------------------------------------------------------------ */
/* Test 13: a low zener read in reverse is not told from an LED        */
/* ------------------------------------------------------------------ */
static void test_diode_family_zener_reversed(void)
{
    TEST("Diode family: 3 V and 3.6 V zeners in reverse land in the LED rows");

    /* 1N4727A (3 V) in reverse: 2.463 V at 1 mA, the green LED 2.481 V */
    ASSERT(comp_test_diode_family(2.463f, 1e-3f) == DIODE_FAMILY_LED_BLUE, "1N4727A reversed at 1 mA");
    /* 1N4729A (3.6 V) in reverse: 2.527 V at 500 uA, the sweep's last */
    ASSERT(comp_test_diode_family(2.527f, 500e-6f) == DIODE_FAMILY_LED_BLUE, "1N4729A reversed at 500 uA");
    /* The same two, forward, are silicon junctions: that is what tells them */
    ASSERT(comp_test_diode_family(0.721f, 1e-3f) == DIODE_FAMILY_SILICON, "1N4727A forward");
    ASSERT(comp_test_diode_family(0.659f, 500e-6f) == DIODE_FAMILY_SILICON, "1N4729A forward");
    PASS();
}

/* ------------------------------------------------------------------ */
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
    test_diode_family_bounds();
    test_diode_family_unknown();
    test_diode_family_zener_reversed();
    test_diode_family_names();

    printf("========================================\n");
    printf("Results: %d/%d passed, %d failed\n",
           tests_passed, tests_run, tests_failed);

    return tests_failed > 0 ? 1 : 0;
}
