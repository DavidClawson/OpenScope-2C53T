/* See trig_pos.h. */
#include "trig_pos.h"
#include <stdio.h>

static bool on_screen(int32_t tx) { return tx >= TRIG_POS_X_MIN && tx <= TRIG_POS_X_MAX; }

int32_t trig_pos_clamp(int32_t tx, bool wide)
{
    const int32_t lo = wide ? TRIG_POS_CENTRE - TRIG_POS_D_AFTER  : TRIG_POS_X_MIN;
    const int32_t hi = wide ? TRIG_POS_CENTRE + TRIG_POS_D_BEFORE : TRIG_POS_X_MAX;
    return tx < lo ? lo : tx > hi ? hi : tx;
}

static int32_t step_at(int32_t mag)
{
    int32_t s = 16;
    if (mag >= 256)
        for (s = 64; mag >= 8 * s; s *= 2) { }
    return s;
}

int32_t trig_pos_step(int32_t tx, int dir, bool wide)
{
    int32_t d = TRIG_POS_CENTRE - tx;
    const int sign = (d > 0) ? 1 : (d < 0) ? -1 : (dir > 0 ? -1 : 1);
    int32_t mag = d < 0 ? -d : d;
    if ((dir > 0) == (sign < 0)) {              /* away from the middle */
        const int32_t s = step_at(mag);
        mag = (mag / s + 1) * s;
    } else {                                    /* back towards it */
        const int32_t s = step_at(mag - 1);
        mag = ((mag - 1) / s) * s;
    }
    return trig_pos_clamp(TRIG_POS_CENTRE - sign * mag, wide);
}

int32_t trig_pos_at_rate(int32_t tx, float fs_set, float fs_now)
{
    if (on_screen(tx) || fs_set <= 0.0f || fs_now <= 0.0f || fs_set == fs_now)
        return tx;
    const float d = (float)(TRIG_POS_CENTRE - tx) * (fs_now / fs_set);
    /* Clamp as a float: a fast rate can scale past int32. */
    if (d >= (float)TRIG_POS_D_AFTER)   return TRIG_POS_CENTRE - TRIG_POS_D_AFTER;
    if (d <= -(float)TRIG_POS_D_BEFORE) return TRIG_POS_CENTRE + TRIG_POS_D_BEFORE;
    return TRIG_POS_CENTRE - (int32_t)(d < 0.0f ? d - 0.5f : d + 0.5f);
}

uint16_t trig_pos_samples_after(int32_t tx)
{
    if (on_screen(tx))
        return TRIG_POS_N_STOCK;
    int32_t n = (int32_t)TRIG_POS_N_STOCK + (TRIG_POS_CENTRE - trig_pos_clamp(tx, true));
    if (n < 16) n = 16;
    return (uint16_t)(n & ~1);                  /* the FPGA ignores bit 0 */
}

void trig_pos_label(int32_t tx, float sec_per_sample, char *out, uint32_t n)
{
    const int32_t d = TRIG_POS_CENTRE - tx;
    const uint32_t mag = (uint32_t)(d < 0 ? -d : d);
    const char *side = d < 0 ? "before" : "after";
    if (d == 0) {
        snprintf(out, n, "Trigger centred");
        return;
    }
    if (sec_per_sample <= 0.0f) {
        snprintf(out, n, "%lu smp %s trigger", (unsigned long)mag, side);
        return;
    }
    /* Integer formatting: nano.specs has no float printf. */
    float t = (float)mag * sec_per_sample;
    const char *u = "s";
    if      (t < 0.9999e-6f) { t *= 1e9f; u = "ns"; }
    else if (t < 0.9999e-3f) { t *= 1e6f; u = "us"; }
    else if (t < 0.9999f)    { t *= 1e3f; u = "ms"; }
    if (t < 99.995f) {
        const uint32_t c = (uint32_t)(t * 100.0f + 0.5f);
        snprintf(out, n, "%lu.%02lu%s %s trigger", (unsigned long)(c / 100u), (unsigned long)(c % 100u), u, side);
    } else {
        snprintf(out, n, "%lu%s %s trigger", (unsigned long)(t + 0.5f), u, side);
    }
}
