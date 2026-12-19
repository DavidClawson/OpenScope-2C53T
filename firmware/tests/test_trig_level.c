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
    /* A level saved before `fine` existed still means the code it meant then. */
    for (int r = -100; r <= 100; r++) {
        int c = 128 + r * 256 / SCOPE_LEVEL_SPAN;
        if (c < 1) c = 1;
        if (c > 254) c = 254;
        CHECK(trig_level_q4(r, 0) == c * 16 && trig_level_code(trig_level_q4(r, 0)) == c, "rows %d", r);
    }
    CHECK(trig_level_q4(0, 0) == 2048, "0 is mid-scale");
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
    printf("test_trig_level: %s\n", fails ? "FAILED" : "PASS");
    return fails != 0;
}
