/* Trigger level arithmetic (src/dsp/trig_level.c). Run: make test-trig-level */
#include <stdio.h>
#include "trig_level.h"
#include "../ui/scope_geom.h"

uint16_t g_scope_plot_bot, g_scope_vis_bot;
static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("  FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void)
{
    /* Every level survives being saved and restored. */
    for (int32_t q = TRIG_LEVEL_Q4_MIN; q <= TRIG_LEVEL_Q4_MAX; q++) {
        int16_t r; uint8_t f;
        trig_level_split(q, &r, &f);
        CHECK(trig_level_q4(r, f) == q && r >= -100 && r <= 100 && f < 32, "q4 %d -> %d + %u -> %d", (int)q, r, f, (int)trig_level_q4(r, f));
        if (fails > 5) return 1;
    }
    /* Rows count from the code that fires at 0 V, 1.5 codes each. */
    for (int r = -100; r <= 100; r++) {
        int c = TRIG_LEVEL_ZERO_CODE + r * 256 / SCOPE_LEVEL_SPAN;
        if (c < TRIG_LEVEL_FIRE_OFFSET) c = TRIG_LEVEL_FIRE_OFFSET;
        if (c > 254) c = 254;
        CHECK(trig_level_q4(r, 0) == c * 16 && trig_level_code(trig_level_q4(r, 0)) == c, "rows %d", r);
    }
    /* Level 0 fires at 0 V: code 156, which the FPGA compares as record 128,
     * where scope_zero parks 0 V and the fixed scale draws its centre line.
     * Until 2026-12-29 it was code 128 (record 100), 1.1 div under 0 V. */
    CHECK(TRIG_LEVEL_ZERO_CODE == 156 && SCOPE_ZERO_RECORD == 128, "zero code %d record %d",
          TRIG_LEVEL_ZERO_CODE, SCOPE_ZERO_RECORD);
    CHECK(trig_level_q4(0, 0) == 156 * 16, "0 is 0 V");
    CHECK(trig_level_code(trig_level_q4(0, 0)) - TRIG_LEVEL_FIRE_OFFSET == SCOPE_ZERO_RECORD, "0 fires on the 0 V record");
    CHECK(trig_level_q4(100, 255) == TRIG_LEVEL_Q4_MAX, "a corrupt fine stays in range");
    CHECK(trig_level_code(2048) == 128 && trig_level_code(2049) == 129 && trig_level_code(2063) == 129, "whole code at or above");
    /* Separate presses: one code, or an eighth, and back. */
    trig_level_run_t run = { 0, 0, 0 };
    CHECK(trig_level_step(&run, 2048, +1, false, 1000) == 2064, "one code up");
    CHECK(trig_level_step(&run, 2064, -1, false, 1100) == 2048, "one code down");
    CHECK(trig_level_step(&run, 2048, +1, true, 5000) == 2050, "an eighth up");
    CHECK(trig_level_step(&run, 2050, +1, true, 5400) == 2052, "slow presses stay fine");
    CHECK(trig_level_step(&run, 2052, +1, false, 9000) == 2064, "up from a fraction: the next code");
    CHECK(trig_level_step(&run, 2052, -1, false, 9900) == 2048, "down from a fraction: the code below");
    /* Big steps land on round levels counted from 0 V, above and below it.
     * Negative control: counted from code 0, as before 2026-12-29, the step
     * down from z + 5x8 codes + 1 would land at 3072, not on z + 5x8 codes. */
    {
        const int32_t z = TRIG_LEVEL_ZERO_CODE * 16;
        trig_level_run_t big = { 20000, -1, 12 };        /* held: 8-code steps */
        CHECK(trig_level_step(&big, z + 5 * 128 + 16, -1, false, 20100) == z + 5 * 128, "8 codes down lands on 0 V + 40");
        CHECK(((z + 5 * 128 + 16 - 1) / 128) * 128 != z + 5 * 128, "the negative control can fail");
        big.n = 12; big.last_ms = 30000;
        CHECK(trig_level_step(&big, z - 3 * 128 - 16, -1, false, 30100) == z - 4 * 128, "below 0 V too");
        big.n = 12; big.dir = +1; big.last_ms = 40000;
        CHECK(trig_level_step(&big, z - 3 * 128 - 16, +1, false, 40100) == z - 3 * 128, "and up");
        big.n = 12; big.last_ms = 50000;
        CHECK(trig_level_step(&big, z - 128, +1, false, 50100) == z, "up onto 0 V");
    }
    /* Held: speeds up, never turns back, reaches the end, and a change of
     * direction or a pause starts small again. Also across the tick wrap. */
    for (int fine = 0; fine < 2; fine++) {
        uint32_t t = 0xFFFFFF00u; int32_t q = 2048; int n = 0;
        run.n = 0; run.dir = 0;
        while (q < TRIG_LEVEL_Q4_MAX && n < 200) {
            int32_t u = trig_level_step(&run, q, +1, fine, t);
            CHECK(u > q && u - q <= 128, "held: %d -> %d", (int)q, (int)u);
            q = u; n++; t += 150;
        }
        printf("  held %s: mid-scale to the top in %d repeats\n", fine ? "fine" : "whole", n);
        CHECK(n <= (fine ? 45 : 30), "%d repeats", n);
        int32_t d = trig_level_step(&run, q, -1, fine, t + 150);
        CHECK(q - d == (fine ? 2 : 16), "turning round starts small: %d", (int)(q - d));
        CHECK(trig_level_step(&run, TRIG_LEVEL_Q4_MAX, +1, fine, t + 9000) == TRIG_LEVEL_Q4_MAX, "stops at the top");
        CHECK(trig_level_step(&run, TRIG_LEVEL_Q4_MIN, -1, fine, t + 18000) == TRIG_LEVEL_Q4_MIN, "stops at the bottom");
    }
    /* A moved 0 V (vertical position, #146): 0 V anywhere from code 28 to
     * 228. The wire's whole range stays reachable by stepping, every split
     * fits `fine`, and what the rows can say round-trips. */
    for (int32_t zc = 28; zc <= 228; zc += 25) {
        const int32_t z = zc * 16;
        CHECK(trig_level_q4_at(0, 0, z) == z, "zero %d: rows 0 is 0 V", (int)zc);
        trig_level_run_t run = {0};
        int32_t q = z;
        uint32_t t = 100000;
        for (int i = 0; i < 400; i++, t += 150) q = trig_level_step_at(&run, q, +1, false, t, z);
        CHECK(q == TRIG_LEVEL_Q4_MAX, "zero %d: held UP stops at %d, not the top", (int)zc, (int)q);
        t += 10000;
        for (int i = 0; i < 400; i++, t += 150) q = trig_level_step_at(&run, q, -1, false, t, z);
        CHECK(q == TRIG_LEVEL_Q4_MIN, "zero %d: held DOWN stops at %d, not the bottom", (int)zc, (int)q);
        for (int32_t w = TRIG_LEVEL_Q4_MIN; w <= TRIG_LEVEL_Q4_MAX; w += 8) {
            int16_t r; uint8_t f;
            trig_level_split_at(w, z, &r, &f);
            const int32_t back = trig_level_q4_at(r, f, z);
            const bool sayable = w >= trig_level_q4_at(-100, 0, z) && w <= trig_level_q4_at(100, 0, z);
            CHECK(f < 32 && r >= -100 && r <= 100, "zero %d q4 %d: rows %d fine %u", (int)zc, (int)w, r, f);
            CHECK(!sayable || back == w, "zero %d q4 %d -> %d + %u -> %d", (int)zc, (int)w, r, f, (int)back);
        }
        /* Big steps land on round levels from THIS zero. */
        trig_level_run_t big = {0};
        for (int i = 0; i < 12; i++) (void)trig_level_step_at(&big, z, +1, false, 200000 + 150u * i, z);
        const int32_t u = trig_level_step_at(&big, z + 5 * 128 + 16, -1, false, 200000 + 150u * 12, z);
        CHECK(u == (z + 5 * 128 > TRIG_LEVEL_Q4_MAX ? TRIG_LEVEL_Q4_MAX : z + 5 * 128) ||
              z + 5 * 128 + 16 > TRIG_LEVEL_Q4_MAX, "zero %d: 8 codes down lands on 0 V + 40 (%d)", (int)zc, (int)u);
    }
    /* The plain helpers are the same at code 156. */
    {   int16_t r1, r2; uint8_t f1, f2;
        trig_level_split(170 * 16 + 3, &r1, &f1);
        trig_level_split_at(170 * 16 + 3, TRIG_LEVEL_ZERO_CODE * 16, &r2, &f2);
        CHECK(r1 == r2 && f1 == f2 && trig_level_q4(r1, f1) == trig_level_q4_at(r2, f2, 156 * 16), "plain == at 156");
    }
    printf("test_trig_level: %s\n", fails ? "FAILED" : "PASS");
    return fails != 0;
}
