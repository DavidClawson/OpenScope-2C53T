/*
 * xy_servo_step(): when the X-Y view may move an offset DAC (#194).
 *
 * [1] the rule itself: odd generation, same record, too few commits since the
 *     write, inside the settle time, deadband, clamp, pinned rail, wrap.
 * [2] STOPPED: a frozen off-centre record for 10 s. The rule writes nothing;
 *     the old rule (a step on every redraw) is the negative control and must
 *     wind the DAC to a rail.
 * [3] RUNNING, against a model of the hardware: a record commits every
 *     `period` ms (+-15), each captured over the 100 ms before its commit; the
 *     DAC settles with a first-order lag `tau`; 0.127 ADC codes per DAC count
 *     (unit #1, 2026-12-29); a 50-code sine clipped at 0 and 227; a redraw
 *     every 200 ms. Grid: tau 60/150/300 ms x period 300 (NORMAL at 0x10),
 *     475 (AUTO's free-run budget at 0x10), 700 and 1000 ms, from mid-way and
 *     from both rails. The rule must settle in the deadband every time.
 *     Negative control: with 1000 ms records the old rule (a step on every
 *     redraw) must never settle.
 *
 * What the model does and doesn't say: with records every 475 ms or faster the
 * OLD rule settles too (in 1.4-15 s), so the model reproduces a lasting swing
 * only with slow records. The swing seen on unit #1 (#194) came after CH2 was
 * turned on while stopped, at 0x10; that the records were that slow then is
 * plausible (AUTO free-run while the trace misses the level) but not shown.
 * The capture timing and the lag are estimates, not measurements; the ownfpga
 * design's faster commits (it has no hold) are not modelled.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include "xy_servo.h"

static int fails = 0;
#define CHECK(cond, ...) do { if (cond) { printf("  PASS: "); } else { printf("  FAIL: "); fails++; } \
                              printf(__VA_ARGS__); printf("\n"); } while (0)

/* The pre-#194 rule, kept here only as the negative control. */
static bool old_step(int *dac, int mid)
{
    int e = XY_SERVO_TARGET - mid;
    if (e <= XY_SERVO_DEADBAND && e >= -XY_SERVO_DEADBAND) return false;
    *dac += e * XY_SERVO_GAIN;
    if (*dac < 0) *dac = 0; else if (*dac > 4095) *dac = 4095;
    return true;
}

/* ---- plant ------------------------------------------------------------ */
#define SLOPE   0.127      /* ADC codes per DAC count */
#define CENTER  2613       /* DAC code that puts the signal at mid-scale */
#define AMP     25.0       /* half the sine, in ADC codes */
#define TOP     227.0      /* highest code a record shows */

static double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }
static int record_mid(double dac_analog)
{
    double c = 128.0 + SLOPE * (dac_analog - CENTER);
    return (int)((clampd(c - AMP, 0, TOP) + clampd(c + AMP, 0, TOP)) / 2.0);
}

typedef struct { int settled_ms; int last_out_ms; int rails; int writes; int final_mid; } run_t;

/* Run `ms` of RUN with either rule from DAC code `start`. */
static run_t run(bool use_new, int start, int ms, double tau, int period)
{
    xy_servo_t s;
    int dac = start;                    /* old rule's state */
    xy_servo_reset(&s, start, 0, 0);
    double analog = start;
    uint32_t gen = 0;
    int pub_mid = record_mid(analog);   /* the published record */
    double cap_acc = 0; int cap_n = 0;
    int next_commit = period, next_draw = 200;
    unsigned rng = 12345u;
    run_t r = { -1, -1, 0, 0, 0 };
    for (int t = 1; t <= ms; t++) {
        int target = use_new ? s.dac : dac;
        analog += (target - analog) / tau;              /* DAC settle */
        if (t >= next_commit - 100) { cap_acc += analog; cap_n++; }
        if (t == next_commit) {
            pub_mid = record_mid(cap_acc / cap_n);
            cap_acc = 0; cap_n = 0;
            gen += 2u;
            rng = rng * 1103515245u + 12345u;
            next_commit = t + period - 15 + (int)((rng >> 16) % 31u);
        }
        if (t == next_draw) {
            next_draw = t + 200;
            bool w = use_new ? xy_servo_step(&s, pub_mid, gen, (uint32_t)t) : old_step(&dac, pub_mid);
            r.writes += w;
            if (pub_mid <= 25 || pub_mid >= 202) r.rails++;  /* a sine touching 0 or 227 */
            int e = pub_mid - XY_SERVO_TARGET;
            if (e > XY_SERVO_DEADBAND + 1 || e < -(XY_SERVO_DEADBAND + 1)) r.last_out_ms = t;
        }
    }
    r.final_mid = pub_mid;
    r.settled_ms = r.last_out_ms;       /* last redraw outside the band */
    return r;
}

int main(void)
{
    printf("[1] the rule\n");
    {
        xy_servo_t s;
        xy_servo_reset(&s, 2048, 100, 1000);
        CHECK(!xy_servo_step(&s, 60, 101, 2000), "odd generation (commit in progress): no step");
        CHECK(!xy_servo_step(&s, 60, 102, 2000), "one commit after the write: no step");
        CHECK(!xy_servo_step(&s, 60, 104, 1200), "two commits but 200 ms after the write: no step");
        CHECK(xy_servo_step(&s, 60, 104, 2000) && s.dac == 2048 + 68 * 5,
              "two commits and 1 s after the write: one step, 2048 -> %d", s.dac);
        CHECK(!xy_servo_step(&s, 60, 104, 3000), "the same record again: no second step");
        CHECK(!xy_servo_step(&s, 60, 106, 3000), "one commit after that step: no step");
        int d = s.dac;
        CHECK(!xy_servo_step(&s, 131, 110, 9000) && s.dac == d, "error 3, inside the deadband: no step");
        CHECK(!xy_servo_step(&s, 131, 112, 9500), "a later record inside the deadband: no step either");

        xy_servo_reset(&s, 4090, 0, 0);
        CHECK(xy_servo_step(&s, 0, 4, 1000) && s.dac == 4095, "clamped at 4095");
        CHECK(!xy_servo_step(&s, 0, 8, 2000), "pinned at 4095, error still positive: no write");
        xy_servo_reset(&s, 10, 0, 0);
        CHECK(xy_servo_step(&s, 227, 4, 1000) && s.dac == 0, "clamped at 0");

        xy_servo_reset(&s, 2048, 0xFFFFFFFCu, 0);
        CHECK(!xy_servo_step(&s, 60, 0xFFFFFFFEu, 1000), "across the wrap: one commit, no step");
        CHECK(xy_servo_step(&s, 60, 0u, 1000), "across the wrap: two commits, a step");
        xy_servo_reset(&s, 2048, 0, 0xFFFFFF00u);
        CHECK(!xy_servo_step(&s, 60, 8, 0x00000010u), "ms clock wraps 272 ms after the write: still settling");
        CHECK(xy_servo_step(&s, 60, 8, 0x00000100u), "ms clock wraps 512 ms after the write: a step");
    }

    printf("[2] stopped: a frozen record 60 codes low, 50 redraws (10 s)\n");
    {
        xy_servo_t s; int writes = 0;
        xy_servo_reset(&s, 2048, 40, 0);
        for (int i = 1; i <= 50; i++) writes += xy_servo_step(&s, 68, 40, (uint32_t)(i * 200));
        CHECK(writes == 0 && s.dac == 2048, "new rule: %d writes, DAC %d", writes, s.dac);
        int dac = 2048, ow = 0;
        for (int i = 1; i <= 50; i++) ow += old_step(&dac, 68);
        CHECK(dac == 4095, "negative control, old rule: %d writes, DAC wound to %d (expected the rail, 4095)", ow, dac);
    }

    printf("[3] running, hardware model, 30 s each (settled = last redraw outside the band)\n");
    {
        const double taus[] = { 60, 150, 300 };
        const int periods[] = { 300, 475, 700, 1000 };
        const int starts[] = { 2048, 0, 4095 };
        int worst = 0, unsettled = 0, offend = 0;
        for (int a = 0; a < 3; a++) for (int b = 0; b < 4; b++) {
            printf("  tau %3.0f ms, records every %4d ms:", taus[a], periods[b]);
            for (int i = 0; i < 3; i++) {
                run_t r = run(true, starts[i], 30000, taus[a], periods[b]);
                printf("  from %4d %5d ms", starts[i], r.last_out_ms);
                if (r.last_out_ms >= 20000) unsettled++;
                if (r.last_out_ms > worst) worst = r.last_out_ms;
                if (abs(r.final_mid - XY_SERVO_TARGET) > XY_SERVO_DEADBAND + 1) offend++;
            }
            printf("\n");
        }
        CHECK(unsettled == 0 && offend == 0,
              "new rule: settled in all 36 runs, the slowest at %d ms; %d ended outside the band", worst, offend);
        int never = 0;
        for (int a = 0; a < 3; a += 2) for (int i = 1; i < 3; i++) {
            run_t r = run(false, starts[i], 30000, taus[a], 1000);
            printf("  old rule, tau %3.0f, 1000 ms records, from %4d: last out of band %5d ms, %3d railed redraws\n",
                   taus[a], starts[i], r.last_out_ms, r.rails);
            never += r.last_out_ms >= 25000;
        }
        CHECK(never == 4, "negative control: the old rule never settles with 1000 ms records (%d of 4)", never);
    }

    printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
