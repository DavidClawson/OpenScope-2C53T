/*
 * Host test for the autoset decisions (ui/autoset.c).
 *
 *   make test-autoset
 *
 * Ported from s00500's fork (EXP-90). The fork's range tests placed signals
 * with its per-unit 0 V model, which main does not have; here the vertical
 * search is driven against SIMULATED units whose 0 V per range the search is
 * never told (test_vertical_search), including one whose sensitive ranges
 * sit on a rail. Gains are the real table (scope_cal.c). Built twice, for
 * stock's FPGA design and for ours (-DFPGA_HW_EDGE_SELECT=1), because the
 * timebase table differs at 0x05.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "autoset.h"
#include "scope_cal.h"
#include "scope_timebase.h"
#include "../dsp/adc_rail.h"
#include "../dsp/trig_level.h"

static int failures;
#define CHECK(cond, ...) do { \
    if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } \
} while (0)

#define N 1023u   /* 1024 minus the head skip, as the firmware passes */
#define PI_F 3.14159265f

static uint8_t rec[N];

static void sine(float period, float lo, float hi)
{
    for (unsigned i = 0; i < N; i++) {
        const float v = (lo + hi) / 2 + (hi - lo) / 2 * sinf(2.0f * PI_F * (float)i / period);
        rec[i] = (uint8_t)(v + 0.5f);
    }
}

static void test_stats(void)
{
    autoset_stats_t st;
    sine(50.0f, 40.0f, 200.0f);
    autoset_stats(rec, N, &st);
    CHECK(st.lo <= 42 && st.lo >= 40 && st.hi >= 198 && st.hi <= 200, "sine levels %u..%u", st.lo, st.hi);
    CHECK(fabsf(st.mean - 120.0f) < 1.5f, "sine mean %.2f", st.mean);
    CHECK(!st.clipped && autoset_in_band(&st), "an unclipped sine reads clipped");

    /* A quiet record with one glitch: the glitch must not set the level. */
    memset(rec, 48, N);
    for (unsigned i = 0; i < N; i += 7) rec[i] = 49;
    rec[300] = 250;
    autoset_stats(rec, N, &st);
    CHECK(st.hi <= 49, "one glitch set the top level to %u", st.hi);

    /* Clipping at the rails a stored record really has (adc_rail.h: 227 on
     * top, 1..3 at the bottom). One sample at a rail is a glitch. */
    rec[300] = 48;
    rec[10] = ADC_RAIL_HI;
    autoset_stats(rec, N, &st);
    CHECK(!st.clipped, "one sample at the rail counted as clipping");
    sine(50.0f, 40.0f, 260.0f);
    for (unsigned i = 0; i < N; i++) if (rec[i] > ADC_RAIL_HI) rec[i] = ADC_RAIL_HI;
    autoset_stats(rec, N, &st);
    CHECK(st.clipped && !autoset_in_band(&st), "a sine cut at 227 not seen as clipped");
    for (unsigned i = 0; i < N; i++) {
        const float v = 30.0f + 70.0f * sinf(2.0f * PI_F * (float)i / 50.0f);
        rec[i] = (v < (float)ADC_RAIL_LO) ? (uint8_t)ADC_RAIL_LO : (uint8_t)(v + 0.5f);
    }
    autoset_stats(rec, N, &st);
    CHECK(st.clipped, "a sine cut at the floor (3) not seen as clipped");

    /* In the converter but at its edge: not in band (the margin). */
    sine(50.0f, 4.0f, 100.0f);
    autoset_stats(rec, N, &st);
    CHECK(!st.clipped && !autoset_in_band(&st), "a record down at 4 counts read in band");
}

static void test_cycles(void)
{
    autoset_stats_t st;
    const float periods[] = { 8.0f, 50.0f, 137.3f, 400.0f };
    for (unsigned k = 0; k < 4; k++) {
        sine(periods[k], 60.0f, 160.0f);
        autoset_stats(rec, N, &st);
        const float cps = autoset_cycles_per_sample(rec, N, st.lo, st.hi);
        CHECK(fabsf(cps * periods[k] - 1.0f) < 0.03f, "period %.1f: %.5f cycles/sample", periods[k], cps);
    }
    /* Noise only (+/-1 count) and DC: nothing to count. */
    for (unsigned i = 0; i < N; i++) rec[i] = (uint8_t)(48 + (int)(i * 7u % 3u) - 1);
    autoset_stats(rec, N, &st);
    CHECK(autoset_cycles_per_sample(rec, N, st.lo, st.hi) == 0.0f, "noise counted as a signal");
    memset(rec, 120, N);
    CHECK(autoset_cycles_per_sample(rec, N, 120, 120) == 0.0f, "DC counted as a signal");
    /* Less than two cycles in the record: refuse rather than guess. */
    sine(2000.0f, 60.0f, 160.0f);
    autoset_stats(rec, N, &st);
    CHECK(autoset_cycles_per_sample(rec, N, st.lo, st.hi) == 0.0f, "half a cycle gave a rate");
    /* A noisy square wave still counts once per period (hysteresis). */
    for (unsigned i = 0; i < N; i++)
        rec[i] = (uint8_t)(((i / 40u) % 2u ? 180 : 50) + (int)(i * 13u % 5u) - 2);
    autoset_stats(rec, N, &st);
    const float cps = autoset_cycles_per_sample(rec, N, st.lo, st.hi);
    CHECK(fabsf(cps * 80.0f - 1.0f) < 0.03f, "square, period 80: %.5f", cps);
}

/* The span picker alone: gain ratios, no 0 V anywhere. */
static void test_pick_range(void)
{
    /* 150 counts on CH1 range 5 (19.92 mV/count) = 2.99 V. Alone (5.5 div =
     * 176 counts) it stays on 5; range 4 (7.82) would be 382 counts. */
    CHECK(autoset_pick_range(1, 5, 150.0f, 0, 5.5f) == 5, "150 counts r5: r%u",
          autoset_pick_range(1, 5, 150.0f, 0, 5.5f));
    /* The same in a true-scale half (2.8 div = 89.6 counts): range 6
     * (39.63: 75 counts). */
    CHECK(autoset_pick_range(1, 5, 150.0f, 0, 2.8f) == 6, "150 counts r5 split: r%u",
          autoset_pick_range(1, 5, 150.0f, 0, 2.8f));
    /* 3 counts on range 9 (384.2) = 1.15 V: range 4 would be 147 counts. */
    CHECK(autoset_pick_range(1, 9, 3.0f, 0, 5.5f) == 4, "3 counts r9: r%u",
          autoset_pick_range(1, 9, 3.0f, 0, 5.5f));
    /* A floor is never undercut. */
    CHECK(autoset_pick_range(1, 9, 3.0f, 6, 5.5f) == 6, "floor 6: r%u",
          autoset_pick_range(1, 9, 3.0f, 6, 5.5f));
    /* A flat record (0 counts) counts as one count of quantisation, so a flat
     * range 9 is not taken for a signal that fits range 0. */
    CHECK(autoset_pick_range(2, 9, 0.0f, 0, 5.5f) == 3, "flat r9: r%u",
          autoset_pick_range(2, 9, 0.0f, 0, 5.5f));
    /* Too big for anything: the least sensitive range, not a refusal. */
    CHECK(autoset_pick_range(1, 9, 220.0f, 0, 5.5f) == 9, "220 counts r9: r%u",
          autoset_pick_range(1, 9, 220.0f, 0, 5.5f));
    /* No such channel: no gain anywhere. */
    CHECK(autoset_pick_range(3, 5, 10.0f, 0, 5.5f) == 9, "ch3 picked a range");
}

/* ── The no-zero path: a simulated unit ──────────────────────────────────
 * The search sees only records. The unit puts 0 V at zero[r] counts on range
 * r (unknown to the search), and the signal swings vmin..vmax volts. */
typedef struct {
    float zero[AUTOSET_RANGES];
} unit_t;

static void unit_record(const unit_t *u, uint8_t ch, uint8_t r, float vmin, float vmax)
{
    const float g = scope_cal_mv_per_count(ch, r) / 1000.0f;
    for (unsigned i = 0; i < N; i++) {
        const float v = (vmin + vmax) / 2 + (vmax - vmin) / 2 * sinf(2.0f * PI_F * (float)i / 61.0f);
        float c = u->zero[r] + v / g + (float)((int)(i * 7u % 3u) - 1);   /* +/-1 count noise */
        if (c < (float)ADC_RAIL_LO) c = (float)ADC_RAIL_LO;
        if (c > (float)ADC_RAIL_HI) c = (float)ADC_RAIL_HI;
        rec[i] = (uint8_t)(c + 0.5f);
    }
}

/* The best a search could do with the unit in hand: the most sensitive range
 * whose record is in band with the span inside the target. */
static uint8_t oracle(const unit_t *u, uint8_t ch, float vmin, float vmax, float tdiv)
{
    for (uint8_t r = 0; r < AUTOSET_RANGES; r++) {
        autoset_stats_t st;
        unit_record(u, ch, r, vmin, vmax);
        autoset_stats(rec, N, &st);
        if (autoset_in_band(&st) && (float)(st.hi - st.lo) <= tdiv * SCOPE_CAL_COUNTS_PER_DIV)
            return r;
    }
    return AUTOSET_RANGES - 1u;
}

/* Run the search as scope_autoset.c does: measure, decide, move, until a
 * step returns the range it measured. Returns the final range; *steps is
 * the number of captures it took. */
static uint8_t run_search(const unit_t *u, uint8_t ch, uint8_t start, float vmin, float vmax,
                          float tdiv, unsigned *steps)
{
    autoset_vert_t v;
    autoset_vert_init(&v);
    uint8_t r = start;
    for (unsigned k = 1; k <= 20u; k++) {
        autoset_stats_t st;
        unit_record(u, ch, r, vmin, vmax);
        autoset_stats(rec, N, &st);
        const uint8_t next = autoset_vert_next(&v, ch, r, &st, tdiv);
        if (next == r) {
            *steps = k;
            return r;
        }
        r = next;
    }
    *steps = 99u;
    return r;
}

static void search_case(const char *what, const unit_t *u, uint8_t ch, float vmin, float vmax,
                        float tdiv, uint8_t expect)
{
    const uint8_t want = oracle(u, ch, vmin, vmax, tdiv);
    CHECK(want == expect, "%s: the oracle says r%u, the case was written for r%u", what, want, expect);
    for (uint8_t start = 0; start < AUTOSET_RANGES; start++) {
        unsigned steps;
        const uint8_t got = run_search(u, ch, start, vmin, vmax, tdiv, &steps);
        /* 8 = AS_VERT_ITERS in scope_autoset.c */
        CHECK(got == want && steps <= 8u, "%s from r%u: r%u in %u steps (want r%u)",
              what, start, got, steps, want);
    }
}

static void test_vertical_search(void)
{
    unit_t mid, low, railed, twisted;
    for (unsigned r = 0; r < AUTOSET_RANGES; r++) {
        mid.zero[r] = 120.0f;                          /* 0 V near mid-scale */
        low.zero[r] = 50.0f;                           /* 0 V low, as EXP-89 saw */
        railed.zero[r] = (r < 4u) ? 240.0f : 115.0f;   /* r0-r3 sit on the top rail */
        twisted.zero[r] = 60.0f + 15.0f * (float)(r % 3u);   /* no pattern at all */
    }
    /* 3 Vpp about 0 V: r5 (150 counts) alone, r6 (76) in a true-scale half. */
    search_case("3 Vpp, 0 V mid", &mid, 1, -1.5f, 1.5f, 5.5f, 5);
    search_case("3 Vpp, 0 V mid, split", &mid, 1, -1.5f, 1.5f, 2.8f, 6);
    /* The same on 0 V sitting low: -1.5 V leaves r5 (50 - 75 < 6), so r6. */
    search_case("3 Vpp, 0 V low", &low, 2, -1.5f, 1.5f, 5.5f, 6);
    /* 0..3 V square-ish (positive only) on 0 V low: r5, 50..201. */
    search_case("0-3 V, 0 V low", &low, 1, 0.0f, 3.0f, 5.5f, 5);
    /* 1.5 V DC with 50 mV ripple, 0 V low: r4 would put it at 242; r5. */
    search_case("1.5 V DC", &low, 1, 1.475f, 1.525f, 5.5f, 5);
    /* 12 V DC: r7 (50 + 153). */
    search_case("12 V DC", &low, 2, 11.95f, 12.05f, 5.5f, 7);
    /* 40 mVpp about 0 V: r0 (100 counts). */
    search_case("40 mVpp", &mid, 1, -0.02f, 0.02f, 5.5f, 0);
    /* The same on a unit whose r0-r3 rail: r4 is the best it has. */
    search_case("40 mVpp, r0-r3 railed", &railed, 2, -0.02f, 0.02f, 5.5f, 4);
    /* Too big for anything: r9, clipped, and the search still ends. */
    search_case("200 Vpp", &mid, 1, -100.0f, 100.0f, 5.5f, 9);

    /* A unit whose zeros follow no rule: the floor rule can stop above the
     * oracle there, but whatever it ends on must hold the signal. */
    for (uint8_t start = 0; start < AUTOSET_RANGES; start++) {
        unsigned steps;
        const uint8_t got = run_search(&twisted, 1, start, -1.0f, 1.0f, 5.5f, &steps);
        autoset_stats_t st;
        unit_record(&twisted, 1, got, -1.0f, 1.0f);
        autoset_stats(rec, N, &st);
        CHECK(steps <= 8u && autoset_in_band(&st), "twisted unit from r%u: r%u in %u steps",
              start, got, steps);
    }
}

static void test_timebase(void)
{
    /* 1 kHz: 3 cycles on 320 samples wants 107 kS/s: 0x0D (125 k, 2.6 cycles). */
    CHECK(autoset_pick_timebase(1000.0f) == 0x0D, "1 kHz: 0x%02X", autoset_pick_timebase(1000.0f));
    /* 20 kHz wants 2.1 MS/s: 0x09 (2.5 M, 2.6 cycles). */
    CHECK(autoset_pick_timebase(20000.0f) == 0x09, "20 kHz: 0x%02X", autoset_pick_timebase(20000.0f));
    /* 50 Hz wants 5.3 kS/s: 0x11 (5 k, 3.2 cycles). */
    CHECK(autoset_pick_timebase(50.0f) == 0x11, "50 Hz: 0x%02X", autoset_pick_timebase(50.0f));
    /* 500 kHz wants 53 MS/s: 0x05 on either design (50 M: 3.2 cycles; ours
     * 62.5 M: 2.6 cycles). */
    CHECK(autoset_pick_timebase(500e3f) == 0x05, "500 kHz: 0x%02X", autoset_pick_timebase(500e3f));
    /* Beyond the ladder: its end. 0x00-0x04 all read 125 MS/s; the tie goes
     * to 0x04, the code EXP-74 measured with in-band tones. */
    CHECK(autoset_pick_timebase(10e6f) == 0x04, "10 MHz: 0x%02X", autoset_pick_timebase(10e6f));
    CHECK(autoset_pick_timebase(0.5f) == 0x14, "0.5 Hz: 0x%02X", autoset_pick_timebase(0.5f));
    CHECK(autoset_pick_timebase(0.0f) == 0xFF, "no frequency must keep the timebase");

    /* The counting ladder: measured on this design, fast to slow, each step
     * 5x..15x slower (so 3 cycles at one rate are under 45 at the last). */
    for (unsigned k = 0; k < AUTOSET_FREQ_CODE_COUNT; k++) {
        const uint8_t c = autoset_freq_codes[k];
        CHECK(scope_timebase_get_tier(c) == SCOPE_TB_MEASURED && scope_timebase_sample_rate(c) > 0.0f,
              "ladder code 0x%02X is not measured on this design", c);
        if (k > 0u) {
            const float ratio = scope_timebase_sample_rate(autoset_freq_codes[k - 1u]) /
                                scope_timebase_sample_rate(c);
            CHECK(ratio >= 5.0f && ratio <= 15.0f, "ladder 0x%02X -> 0x%02X: %.2fx",
                  autoset_freq_codes[k - 1u], c, ratio);
        }
    }
}

static void test_swing_and_level(void)
{
    /* Gain only: 6 counts on r5 = 120 mV is a swing; 5 counts is not, at
     * any gain; 50 counts on r0 = 20 mV is, 40 counts (16 mV) is not. */
    CHECK(autoset_has_swing(1, 5, 100, 106), "6 counts on r5");
    CHECK(!autoset_has_swing(1, 9, 100, 105), "5 counts on r9 (1.9 V) counted: quantisation");
    CHECK(autoset_has_swing(1, 0, 100, 150), "50 counts on r0");
    CHECK(!autoset_has_swing(1, 0, 100, 140), "16 mV on r0 counted");

    /* EXP-90's bench triggers: code 116 for mid 88, 151 for mid 123. */
    CHECK(trig_level_code(autoset_trigger_q4(88.0f, 28, false)) == 116, "mid 88: code %u",
          trig_level_code(autoset_trigger_q4(88.0f, 28, false)));
    CHECK(trig_level_code(autoset_trigger_q4(123.0f, 28, false)) == 151, "mid 123: code %u",
          trig_level_code(autoset_trigger_q4(123.0f, 28, false)));
    /* Whole codes unless fine; fine keeps the half. */
    CHECK(autoset_trigger_q4(88.5f, 28, false) % 16 == 0, "a coarse level between codes");
    CHECK(autoset_trigger_q4(88.5f, 28, true) == (int32_t)(116.5f * 16.0f), "fine mid 88.5: %ld",
          (long)autoset_trigger_q4(88.5f, 28, true));
    /* The same arithmetic as Trigger > Level 50% (input_handler.c), in 1/256
     * counts: q4 = (mid256 + 28 * 256 + 8) / 16, then whole codes. */
    for (int mid2 = 0; mid2 <= 2 * 227; mid2++) {
        const int mid256 = mid2 * 128;
        int32_t l50 = (mid256 + 28 * 256 + 8) / 16;
        l50 = (l50 + 8) & ~15;
        if (l50 < TRIG_LEVEL_Q4_MIN) l50 = TRIG_LEVEL_Q4_MIN;
        if (l50 > TRIG_LEVEL_Q4_MAX) l50 = TRIG_LEVEL_Q4_MAX;
        const int32_t a = autoset_trigger_q4((float)mid2 / 2.0f, 28, false);
        CHECK(a == l50, "mid %.1f: autoset %ld, Level 50%% %ld", (float)mid2 / 2.0f, (long)a, (long)l50);
    }
    CHECK(autoset_trigger_q4(240.0f, 28, true) == TRIG_LEVEL_Q4_MAX, "clamp top");
    CHECK(autoset_trigger_q4(-40.0f, 28, true) == TRIG_LEVEL_Q4_MIN, "clamp bottom");
}

int main(void)
{
    test_stats();
    test_cycles();
    test_pick_range();
    test_vertical_search();
    test_timebase();
    test_swing_and_level();
    if (failures) {
        printf("test_autoset: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_autoset: all passed\n");
    return 0;
}
