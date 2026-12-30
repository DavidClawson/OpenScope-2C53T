/* See trig_level.h. */
#include "trig_level.h"
#include "../ui/scope_geom.h"

#define HELD_MS   250u      /* key repeats come every 150 ms */
#define STEP_MAX  (8 * 16)

static int32_t clamp_q4(int32_t q)
{
    return q < TRIG_LEVEL_Q4_MIN ? TRIG_LEVEL_Q4_MIN : q > TRIG_LEVEL_Q4_MAX ? TRIG_LEVEL_Q4_MAX : q;
}

int32_t trig_level_q4(int rows, uint8_t fine)
{
    if (rows < -100) rows = -100;
    if (rows >  100) rows =  100;
    return clamp_q4(clamp_q4((TRIG_LEVEL_ZERO_CODE + (rows * 256) / SCOPE_LEVEL_SPAN) * 16) + fine);
}

void trig_level_split(int32_t q4, int16_t *rows, uint8_t *fine)
{
    q4 = clamp_q4(q4);
    int r = 100;
    while (r > -100 && (trig_level_q4(r, 0) > q4 || trig_level_q4(r - 1, 0) == trig_level_q4(r, 0)))
        r--;
    *rows = (int16_t)r;
    *fine = (uint8_t)(q4 - trig_level_q4(r, 0));
}

uint8_t trig_level_code(int32_t q4) { return (uint8_t)((clamp_q4(q4) + 15) >> 4); }

int32_t trig_level_step(trig_level_run_t *run, int32_t q4, int dir, bool fine, uint32_t now_ms)
{
    dir = dir > 0 ? 1 : -1;
    if (run->dir == dir && now_ms - run->last_ms < HELD_MS) {
        if (run->n < 255) run->n++;
    } else {
        run->n = 0;
    }
    run->dir = (int8_t)dir;
    run->last_ms = now_ms;
    int32_t s = fine ? 2 : 16;
    for (int i = run->n / 4; i > 0 && s < STEP_MAX; i--) s *= 2;
    /* To the next multiple of the step from 0 V, so big steps land on round
     * levels. Floor division: q4 can sit below the zero code. */
    const int32_t z = TRIG_LEVEL_ZERO_CODE * 16;
    const int32_t d = dir > 0 ? q4 - z : q4 - z - 1;
    const int32_t k = (d >= 0 ? d / s : -((-d + s - 1) / s)) + (dir > 0 ? 1 : 0);
    return clamp_q4(z + k * s);
}
