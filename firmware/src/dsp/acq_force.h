/*
 * When AUTO asks our own FPGA design for a record without a trigger (reg 0x0C,
 * M74), and how long that record takes.
 *
 * Until 2026-12-19 AUTO read the buffer while the FPGA was still writing it
 * whenever no trigger came: chopped traces, with false spikes at the fast
 * rates (EXP-101). Now the FPGA finishes a record on request, so AUTO only
 * ever shows whole ones.
 *
 * Times run from the last handover, which starts a new fill. n is the trigger
 * position, reg 0x0B: the samples from the trigger to the end of the record.
 * The FPGA can fire once 1024 - n samples are in. From there it waits:
 *   - while triggers come, two fills and 550 ms, so a 2 Hz signal keeps its
 *     trigger; a second at most, or one fill if that is longer;
 *   - once they have stopped (free_run), a quarter fill and at least 30 ms, so
 *     the trace keeps moving and a trigger that returns is still caught.
 * Asking too early is harmless: the FPGA waits for the fill, and a trigger
 * that came first wins.
 */
#ifndef ACQ_FORCE_H
#define ACQ_FORCE_H

#include <stdbool.h>
#include <stdint.h>

#define ACQ_RECORD_LEN 1024

static inline uint32_t acq_fill_ms(int32_t samples, float fs)
{
    if (samples <= 0) return 0;
    if (fs <= 0.0f) fs = 12500.0f;              /* the design's own default rate */
    return (uint32_t)((float)samples / fs * 1000.0f) + 1u;
}

/* override_ms: `fpga autowait`, 0 = none. */
static inline uint32_t acq_force_wait_ms(float fs, int32_t n, bool free_run, uint32_t override_ms)
{
    const uint32_t pre = acq_fill_ms(ACQ_RECORD_LEN - n, fs);
    const uint32_t fill = acq_fill_ms(ACQ_RECORD_LEN, fs);
    uint32_t grace;
    if (override_ms) return pre + override_ms;
    if (free_run) {
        grace = fill / 4u;
        return pre + (grace < 30u ? 30u : grace);
    }
    grace = 2u * fill + 550u;
    const uint32_t cap = fill > 1000u ? fill : 1000u;
    return pre + (grace > cap ? cap : grace);
}

/* From the request to the complete record, when the fill is far enough. A
 * delay (n > 1024) is cut short by the slow recorder, and takes the fast one
 * 12 ms at most; a poll that comes too early only costs another. */
static inline uint32_t acq_force_record_ms(float fs, int32_t n)
{
    return acq_fill_ms(n > ACQ_RECORD_LEN ? ACQ_RECORD_LEN : n, fs) + 1u;
}

#endif /* ACQ_FORCE_H */
