/* xy_servo: see xy_servo.h (#194). */
#include "xy_servo.h"

void xy_servo_reset(xy_servo_t *s, int dac, uint32_t gen, uint32_t now_ms)
{
    s->dac       = dac < 0 ? 0 : dac > 4095 ? 4095 : dac;
    s->write_gen = gen & ~1u;
    s->write_ms  = now_ms;
    s->used_gen  = 0;
    s->used      = false;
}

bool xy_servo_step(xy_servo_t *s, int mid, uint32_t gen, uint32_t now_ms)
{
    if (gen & 1u) return false;                          /* commit in progress */
    if (s->used && gen == s->used_gen) return false;     /* same record again */
    /* Generations advance by 2 per commit (odd while one is being written). */
    if ((int32_t)(gen - s->write_gen) < (int32_t)(2u * XY_SERVO_FRESH_COMMITS))
        return false;                                    /* may predate the write */
    if ((uint32_t)(now_ms - s->write_ms) < XY_SERVO_SETTLE_MS)
        return false;                                    /* still settling */
    s->used_gen = gen;
    s->used = true;

    int e = XY_SERVO_TARGET - mid;
    if (e <= XY_SERVO_DEADBAND && e >= -XY_SERVO_DEADBAND) return false;
    int d = s->dac + e * XY_SERVO_GAIN;
    if (d < 0) d = 0; else if (d > 4095) d = 4095;
    if (d == s->dac) return false;                       /* pinned at a rail */
    s->dac       = d;
    s->write_gen = gen;
    s->write_ms  = now_ms;
    return true;
}
