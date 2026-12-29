/*
 * tap_hold_step(): MENU's tap and hold (#146).
 *
 * Press lengths from 0 to 3 s, with the 20 ms release: under 140 ms nothing,
 * 140-799 ms one TAP on release, 800 ms and up one HOLD at 800 ms while still
 * down and nothing on release. A 10 ms glitch in the middle of a hold is not
 * a tap and does not restart the hold; a 30 ms gap is a release. Negative
 * control: the same glitch through a rule with no release debounce (as every
 * other key has) gives a tap.
 */
#include <stdio.h>
#include "tap_hold.h"

static int fails = 0;
#define CHECK(cond, ...) do { if (cond) { printf("  PASS: "); } else { printf("  FAIL: "); fails++; } \
                              printf(__VA_ARGS__); printf("\n"); } while (0)

typedef struct { int taps, holds, hold_at, tap_at; } seen_t;

/* Run a sequence of (pressed, ticks) segments, then 100 idle ticks. */
static seen_t run(const int *seg, int n)
{
    tap_hold_t s = {0};
    seen_t r = {0, 0, -1, -1};
    int t = 0;
    for (int i = 0; i < n; i += 2)
        for (int k = 0; k < seg[i + 1]; k++, t++) {
            tap_hold_event_t e = tap_hold_step(&s, seg[i]);
            if (e == TAP_HOLD_TAP)  { r.taps++;  r.tap_at = t; }
            if (e == TAP_HOLD_HELD) { r.holds++; r.hold_at = t; }
        }
    for (int k = 0; k < 100; k++, t++) {
        tap_hold_event_t e = tap_hold_step(&s, false);
        if (e == TAP_HOLD_TAP)  { r.taps++;  r.tap_at = t; }
        if (e == TAP_HOLD_HELD) { r.holds++; r.hold_at = t; }
    }
    return r;
}

/* Every other key: confirmed press, then any up sample ends it. */
static int naive_taps(const int *seg, int n)
{
    int down = 0, taps = 0;
    for (int i = 0; i < n; i += 2)
        for (int k = 0; k < seg[i + 1]; k++) {
            if (seg[i]) { if (++down == (int)TAP_HOLD_CONFIRM) taps++; }
            else down = 0;
        }
    return taps;
}

int main(void)
{
    printf("[1] press lengths, 0 to 3 s in 2 ms steps\n");
    int bad = 0;
    for (int ticks = 0; ticks <= 1500; ticks++) {
        int seg[] = { 1, ticks };
        seen_t r = run(seg, 2);
        int want_tap  = ticks >= (int)TAP_HOLD_CONFIRM && ticks < (int)TAP_HOLD_HOLD;
        int want_hold = ticks >= (int)TAP_HOLD_HOLD;
        if (r.taps != want_tap || r.holds != want_hold ||
            (want_hold && r.hold_at != (int)TAP_HOLD_HOLD - 1) ||
            (want_tap && r.tap_at != ticks + (int)TAP_HOLD_RELEASE - 1)) {
            if (bad++ < 5) printf("    %d ticks: taps %d holds %d at %d/%d\n", ticks, r.taps, r.holds, r.tap_at, r.hold_at);
        }
    }
    CHECK(bad == 0, "under 140 ms nothing; 140-799 ms one tap, 20 ms after release; "
                    "800 ms+ one hold at 800 ms, nothing on release (%d wrong of 1501)", bad);

    printf("[2] glitches and gaps\n");
    {
        int g[] = { 1, 200, 0, 5, 1, 300 };          /* 400 ms down, then a 10 ms glitch, then 600 ms */
        seen_t r = run(g, 6);
        CHECK(r.taps == 0 && r.holds == 1 && r.hold_at == 399 + 5,
              "a 10 ms glitch at 400 ms: no tap, one hold (at tick %d)", r.hold_at);
        CHECK(naive_taps(g, 6) == 2, "negative control: without the release debounce the glitch splits it into 2 presses");
        int gap[] = { 1, 100, 0, 15, 1, 100 };        /* two 200 ms presses, 30 ms apart */
        r = run(gap, 6);
        CHECK(r.taps == 2 && r.holds == 0, "two 200 ms presses 30 ms apart: two taps (%d)", r.taps);
        int hh[] = { 1, 1200, 0, 50, 1, 450 };        /* a hold, release, a second hold */
        r = run(hh, 6);
        CHECK(r.holds == 2 && r.taps == 0, "hold, release, hold: two holds, no tap");
    }

    printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
