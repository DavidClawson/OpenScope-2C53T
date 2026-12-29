/*
 * The horizontal view: which sample each screen column shows.
 *
 * Since 2026-12-29 (#146) a 32 px division holds 25 samples, so the screen's
 * 320 columns show 250 samples. Every rate in the timebase table is a
 * 1-2.5-5 step, and 25 / fs is then a round 1-2-5 time/div on every code
 * (12.5 kS/s: 2 ms/div, where 32 samples a division gave 2.56 ms). Until
 * then one sample per column.
 *
 * Everything that reasons about time -- the trigger position (trig_pos.h),
 * the mask, the soft trigger's window -- stays in SAMPLES; columns appear
 * only where pixels are painted. Column x shows the sample position
 * x * 25 / 32, which is exactly x * 200 in 1/256 sample, interpolated
 * linearly between its two neighbours; the last column (319) leans on
 * sample 250, so a window reads SCOPE_HVIEW_READ samples.
 */
#ifndef SCOPE_HVIEW_H
#define SCOPE_HVIEW_H

#include <stdint.h>

#define SCOPE_HVIEW_PX_PER_DIV   32
#define SCOPE_HVIEW_SMP_PER_DIV  25
#define SCOPE_HVIEW_SAMPLES      250   /* across 320 px */
#define SCOPE_HVIEW_READ         (SCOPE_HVIEW_SAMPLES + 1)
#define SCOPE_HVIEW_STEP_Q8      (SCOPE_HVIEW_SMP_PER_DIV * 256 / SCOPE_HVIEW_PX_PER_DIV)   /* 200 */

_Static_assert(SCOPE_HVIEW_SMP_PER_DIV * 256 % SCOPE_HVIEW_PX_PER_DIV == 0,
               "the column step must be exact in 1/256 sample");

/* Sample position of column x, in 1/256 sample. */
static inline int32_t scope_hview_pos_q8(int32_t x) { return x * SCOPE_HVIEW_STEP_Q8; }

/* The sample nearest column x. */
static inline int32_t scope_hview_smp(int32_t x) { return (x * SCOPE_HVIEW_STEP_Q8 + 128) >> 8; }

/* The column nearest sample s (any sign). */
static inline int32_t scope_hview_col(int32_t s)
{
    const int32_t n = s * SCOPE_HVIEW_PX_PER_DIV, d = SCOPE_HVIEW_SMP_PER_DIV;
    return n >= 0 ? (n + d / 2) / d : -((-n + d / 2) / d);
}

#endif
