/*
 * AUTO without a trigger on STOCK's FPGA design (our own has acq_force.h).
 *
 * Until 2026-12-19 AUTO showed the memory while the FPGA was still writing it
 * whenever the trigger level missed the signal: chopped into 5 to 10 pieces at
 * 12.5 MS/s and above, and one jump in the trace at slower rates
 * (scripts/auto_stock_check.py, unit #1). Stock's design hands a whole record
 * over only when something triggers, so:
 *   - above 5 kS/s AUTO aims the FPGA's level at the middle of the signal for
 *     one record, then puts the user's level back and listens for it before
 *     aiming again. Such a record is whole, and not a trigger;
 *   - at 5 kS/s and below the memory hardly moves while it is read, so each
 *     read is whole and only starts in the wrong place: it is sorted, and the
 *     trace keeps its 30 updates a second.
 * A flat input has no jumps to show and nothing to aim at: it is shown as read.
 */
#ifndef ACQ_SEEK_H
#define ACQ_SEEK_H

#include <stdbool.h>
#include <stdint.h>
#include "acq_force.h"

#define ACQ_HOLD_MS       202u   /* stock's design waits this long after a handover (EXP-72) */
#define ACQ_SEEK_SPAN     8      /* counts; noise is 4 to 5 */
#define ACQ_SEEK_RETRY_MS 500u   /* after aiming in vain */

static inline bool acq_roll_sorts(float fs) { return fs > 0.0f && fs <= 5000.0f; }

/* The level register value in the middle of a record, 0 if the record is flat.
 * Record values are ADC codes less 28, and the register takes ADC codes. */
static inline uint8_t acq_seek_code(const volatile uint8_t *rec)
{
    uint8_t lo = 255, hi = 0;
    for (int i = 0; i < ACQ_RECORD_LEN; i++) {
        const uint8_t v = rec[i];
        if (v < lo) lo = v;
        if (v > hi) hi = v;
    }
    if ((int)hi - (int)lo < ACQ_SEEK_SPAN) return 0;
    const int code = ((int)lo + (int)hi + 1) / 2 + 28;
    return (uint8_t)(code > 255 ? 255 : code);
}

/* Short waits only after this many aimed records in a row. After one, a slow
 * signal whose trigger the FPGA missed once still gets its normal wait: at
 * 12.5 kS/s a 2 Hz sine hands over every ~500 ms and now and then after 933,
 * and the 30 ms wait chained 3 aimed records from one miss (unit #1,
 * 2026-12-20). */
#define ACQ_SEEK_FREE_RUN_AFTER 2u
static inline bool acq_seek_free_run(unsigned aimed_in_row)
{
    return aimed_in_row >= ACQ_SEEK_FREE_RUN_AFTER;
}

/* From the last handover to aiming: the FPGA's pause, the half record it needs
 * before it can fire, and then time for the user's own trigger. 550 ms keeps a
 * 2 Hz signal's; once triggers have stopped, 30 ms. */
static inline uint32_t acq_seek_wait_ms(float fs, bool free_run)
{
    return ACQ_HOLD_MS + acq_fill_ms(ACQ_RECORD_LEN / 2, fs) + (free_run ? 30u : 550u);
}

/* How long to stay aimed. A signal that does not cross its own middle by then
 * is slower than the screen. */
static inline uint32_t acq_seek_limit_ms(float fs)
{
    return acq_fill_ms(ACQ_RECORD_LEN, fs) + 150u;
}

/* After aiming is cut short (NORMAL, a new level), a record it started can
 * still arrive for this long: half a record, two 30 ms polls and some slack. */
static inline uint32_t acq_seek_stale_ms(float fs)
{
    return acq_fill_ms(ACQ_RECORD_LEN / 2, fs) + 70u;
}

#endif /* ACQ_SEEK_H */
