/*
 * OpenScope 2C53T: autoset decisions (the AUTO key in the scope's time view).
 *
 * Ported from s00500's fork (EXP-90, bench-run there 5/5 from deliberately
 * wrong settings), with one deliberate difference: the fork placed signals in
 * absolute volts using its per-unit 0 V model (EXP-89), and main has no 0 V
 * reference (a gain-only calibration, F44). So everything here works in ADC
 * counts plus the gain table, and nothing claims to know where 0 V is:
 *
 *   vertical   per channel, the most sensitive range on which the record sits
 *              inside the converter (AUTOSET_ADC_LO..HI counts, measured, not
 *              predicted) with its peak to peak at most `target_div`
 *              divisions. A span in counts moves to another range by the gain
 *              ratio; where the level lands there depends on that range's
 *              0 V, which we do not know, so a more sensitive range is only
 *              ever TRIED and kept if a capture on it fits. A range that did
 *              not fit raises a floor the search never goes below again, so
 *              the search ends (each step raises the floor or lowers the best
 *              range known to fit).
 *   timebase   from the signal's cycles per sample, the measured code that
 *              shows about AUTOSET_SCREEN_CYCLES cycles on the 320 columns
 *   trigger    the level at the middle of the source record, in counts, the
 *              way Trigger > Level 50% does it (no volts involved)
 *
 * Position is not set: main's default trace (autofit) fits each record to its
 * band by itself, and channel_state.position does not move a live trace on
 * main. A DC level cannot be told from an open input without a 0 V
 * reference; see scope_autoset.c for what the run does about that.
 *
 * Pure arithmetic on a record and the calibration tables: no hardware, no
 * RTOS, no buffers (the input task's stack is 1.5 KB), host-tested by
 * tests/test_autoset.c. The run that applies the decisions and waits for
 * fresh captures is tasks/scope_autoset.c.
 */
#ifndef AUTOSET_H
#define AUTOSET_H

#include <stdbool.h>
#include <stdint.h>

#define AUTOSET_ADC_LO           6u   /* a record must sit inside these     */
#define AUTOSET_ADC_HI         215u   /* counts on the range it gets          */
#define AUTOSET_SCREEN_CYCLES    3.0f /* cycles on the 320 columns            */
#define AUTOSET_SCREEN_SAMPLES 320.0f /* one sample per column                */
#define AUTOSET_MIN_PP_COUNTS    6u   /* below this a record is noise or DC   */
#define AUTOSET_SIGNAL_MV       20.0f /* a swing: >= 20 mV peak to peak       */
#define AUTOSET_RANGES          10u   /* 0..9, as VDIV_COUNT                  */
#define AUTOSET_NO_RANGE      0xFFu

typedef struct {
    uint8_t lo, hi;      /* 0.5 % and 99.5 % levels: one glitch cannot set them */
    float   mean;
    bool    clipped;     /* >= 0.5 % of samples on a rail (adc_rail.h)         */
} autoset_stats_t;

/* Levels, mean and clipping of n samples (no buffer: counting passes). */
void autoset_stats(const uint8_t *s, uint16_t n, autoset_stats_t *out);

/* Inside the converter with margin, and not clipped. */
bool autoset_in_band(const autoset_stats_t *st);

/* Cycles per sample from rising crossings of the middle of [lo, hi] with
 * hysteresis of an eighth of the span (at least 2 counts). 0 when the span
 * is under AUTOSET_MIN_PP_COUNTS or fewer than two crossings were seen. */
float autoset_cycles_per_sample(const uint8_t *s, uint16_t n, uint8_t lo, uint8_t hi);

/* The most sensitive range in [floor, 9] with a gain on which a span of
 * span_counts, measured on range `from`, is predicted (gain ratio) to fit
 * target_div divisions and the converter window. 9 when none does. */
uint8_t autoset_pick_range(uint8_t ch, uint8_t from, float span_counts,
                           uint8_t floor, float target_div);

/* The vertical search of one channel. */
typedef struct {
    uint8_t floor;       /* no range below this fits (measured)              */
    uint8_t good;        /* most sensitive range seen to fit, or NO_RANGE    */
} autoset_vert_t;

void autoset_vert_init(autoset_vert_t *v);

/* One step: the record `st` was taken on range r. Returns the range to try
 * next; r itself means settled. */
uint8_t autoset_vert_next(autoset_vert_t *v, uint8_t ch, uint8_t r,
                          const autoset_stats_t *st, float target_div);

/* The codes the run counts cycles at, fast to slow, a decade or so apart: a
 * signal is counted at the first rate that shows three cycles of it, so a
 * fast one is never counted aliased at a slow rate. Every code is MEASURED
 * on both FPGA designs (scope_timebase.c; 0x05 is 50 MS/s on stock's design
 * and 62.5 MS/s on ours, so the rate is read from the table, never assumed).
 * The fork started at 0x08; 0x05 extends the unaliased count from 2.5 MHz to
 * 25 MHz. test_autoset checks the tiers and the spacing on both designs. */
#define AUTOSET_FREQ_CODE_COUNT 6u
extern const uint8_t autoset_freq_codes[AUTOSET_FREQ_CODE_COUNT];

/* The measured timebase code showing about AUTOSET_SCREEN_CYCLES cycles of
 * a hz signal on the screen; 0xFF for hz <= 0 (keep the timebase). */
uint8_t autoset_pick_timebase(float hz);

/* A swing worth setting up for: at least AUTOSET_MIN_PP_COUNTS counts and
 * AUTOSET_SIGNAL_MV at the BNC (gain only, no 0 V needed). */
bool autoset_has_swing(uint8_t ch, uint8_t range, uint8_t lo, uint8_t hi);

/* The trigger level, in 1/16 ADC codes (trig_level.h), that fires at record
 * count `mid`: the comparator fires at (code - offset) in record units, so
 * the code is mid + offset (EXP-53/56; offset = -FPGA_ADC_OFFSET = 28).
 * Whole codes only unless `fine`. Clamped to TRIG_LEVEL_Q4_MIN..MAX. */
int32_t autoset_trigger_q4(float mid, int offset, bool fine);

#endif /* AUTOSET_H */
