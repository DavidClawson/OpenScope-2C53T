/* See trig_level.h. */
#include "trig_level.h"
#include "../ui/scope_geom.h"

#define HELD_MS   250u      /* key repeats come every 150 ms */
#define STEP_MAX  (8 * 16)

static int32_t clamp_q4(int32_t q)
{
    return q < TRIG_LEVEL_Q4_MIN ? TRIG_LEVEL_Q4_MIN : q > TRIG_LEVEL_Q4_MAX ? TRIG_LEVEL_Q4_MAX : q;
}

int32_t trig_level_q4_at(int rows, uint8_t fine, int32_t zero_q4)
{
    if (rows < -100) rows = -100;
    if (rows >  100) rows =  100;
    return clamp_q4(clamp_q4(zero_q4 + ((rows * 256) / SCOPE_LEVEL_SPAN) * 16) + fine);
}

void trig_level_split_at(int32_t q4, int32_t zero_q4, int16_t *rows, uint8_t *fine)
{
    /* Into what the rows can say about this zero first: with the zero moved,
     * +-100 rows no longer reach both ends of the wire's range, and the
     * remainder must fit `fine`. */
    const int32_t lo = trig_level_q4_at(-100, 0, zero_q4), hi = trig_level_q4_at(100, 0, zero_q4);
    q4 = clamp_q4(q4);
    if (q4 < lo) q4 = lo;
    if (q4 > hi) q4 = hi;
    int r = 100;
    while (r > -100 && (trig_level_q4_at(r, 0, zero_q4) > q4 ||
                        trig_level_q4_at(r - 1, 0, zero_q4) == trig_level_q4_at(r, 0, zero_q4)))
        r--;
    *rows = (int16_t)r;
    *fine = (uint8_t)(q4 - trig_level_q4_at(r, 0, zero_q4));
}

int32_t trig_level_q4(int rows, uint8_t fine)
{
    return trig_level_q4_at(rows, fine, TRIG_LEVEL_ZERO_CODE * 16);
}

void trig_level_split(int32_t q4, int16_t *rows, uint8_t *fine)
{
    trig_level_split_at(q4, TRIG_LEVEL_ZERO_CODE * 16, rows, fine);
}

uint8_t trig_level_code(int32_t q4) { return (uint8_t)((clamp_q4(q4) + 15) >> 4); }

int32_t trig_level_step_at(trig_level_run_t *run, int32_t q4, int dir, bool fine, uint32_t now_ms,
                           int32_t zero_q4)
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
    const int32_t z = zero_q4;
    const int32_t d = dir > 0 ? q4 - z : q4 - z - 1;
    const int32_t k = (d >= 0 ? d / s : -((-d + s - 1) / s)) + (dir > 0 ? 1 : 0);
    return clamp_q4(z + k * s);
}

int32_t trig_level_step(trig_level_run_t *run, int32_t q4, int dir, bool fine, uint32_t now_ms)
{
    return trig_level_step_at(run, q4, dir, fine, now_ms, TRIG_LEVEL_ZERO_CODE * 16);
}
