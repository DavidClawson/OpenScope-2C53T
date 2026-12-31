/*
 * Scope measurement strip (softkey UI P2, slice 2; findings U03 and F18).
 *
 * Two rows between the plot and the softkey bar, one per channel: a badge
 * in the channel's colour, then four cells ("Vpp 1.99V"). Outside the plot,
 * so the trace never runs under a number (U03), and refreshed whenever a new
 * capture has been committed (F18: the badges inside the plot changed only
 * on a button press).
 *
 * What the four cells show is a PRESET, picked with Measure > Readout:
 *
 *   Basic   Freq  Vpp   Vrms  Duty
 *   Levels  +Pk   -Pk   Vpp   Vrms
 *   Timing  Freq  Per   Rise  Fall
 *
 * Levels are peaks ABOUT THE MEAN, not Max/Min/Mean: the calibration is
 * gain only, with no 0 V reference (scope_cal.h, F44), so an absolute level
 * in volts would be a confident wrong number. +Pk + -Pk is the Vpp beside
 * them by construction (scope_measure.h, lo/hi_robust).
 *
 * This module only FORMATS and DRAWS. The caller (scope_ui.c) measures the
 * records and runs the frequency estimator, so the formatting can be tested
 * on the host against every extreme value without an FPGA.
 */
#ifndef SCOPE_STRIP_MODULE_H
#define SCOPE_STRIP_MODULE_H

#include <stdbool.h>
#include <stdint.h>
#include "scope_measure.h"
#include "scope_geom.h"
#include "theme.h"

typedef enum {
    SCOPE_STRIP_BASIC = 0,
    SCOPE_STRIP_LEVELS,
    SCOPE_STRIP_TIMING,
    SCOPE_STRIP_PRESET_COUNT
} scope_strip_preset_t;

#define SCOPE_STRIP_CELLS     4
#define SCOPE_STRIP_BADGE_W   10
#define SCOPE_STRIP_CELL_X0   (SCOPE_STRIP_BADGE_W + 2)                    /* 12 */
#define SCOPE_STRIP_CELL_W    ((LCD_WIDTH - SCOPE_STRIP_CELL_X0) / SCOPE_STRIP_CELLS)   /* 77 */
#define SCOPE_STRIP_TXT       16

/* How a cell's value is painted. */
typedef enum {
    SCOPE_STRIP_TONE_VALUE = 0,   /* the channel's colour: a measurement */
    SCOPE_STRIP_TONE_NA,          /* dim: nothing to report ("--") */
    SCOPE_STRIP_TONE_CLIP,        /* warning colour: the record touches a rail */
    SCOPE_STRIP_TONE_FS_LOW,      /* warning colour: too few samples per period
                                   * for Freq (#120); a faster timebase answers */
} scope_strip_tone_t;

typedef struct {
    const char *label;
    char        value[SCOPE_STRIP_TXT];
    uint8_t     tone;             /* scope_strip_tone_t */
} scope_strip_cell_t;

/* Everything one row needs, gathered by the caller. */
typedef struct {
    bool  enabled;                /* channel on */
    bool  have;                   /* a live record was measured (m is valid) */
    scope_measure_t m;
    float k;                      /* volts per count; 0 = show ADC counts */
    float hz;                     /* spectral estimate (held); 0 = none */
    float fs;                     /* sample rate of the code in force; 0 = unmeasured */
    bool  peak;                   /* a peak-detect record: min/max pairs, so only
                                   * Vpp means anything (and it is max - min,
                                   * untrimmed: the glitch is the point) */
    bool  fs_low;                 /* hz == 0 because the estimator refused FS_LOW */
} scope_strip_input_t;

uint8_t     scope_strip_preset_get(void);
void        scope_strip_preset_set(uint8_t p);
uint8_t     scope_strip_preset_cycle(void);       /* returns the new preset */
const char *scope_strip_preset_name(uint8_t p);   /* "Basic", "Levels", "Timing" */

/* Format one row's four cells for a preset. Pure: no LCD, no globals. */
void scope_strip_cells(uint8_t preset, const scope_strip_input_t *in,
                       scope_strip_cell_t out[SCOPE_STRIP_CELLS]);

/* True if a label and value fit one cell in font_small with the padding
 * scope_strip_draw_row() uses. The host test runs every preset over
 * extreme inputs through this. */
bool scope_strip_cell_fits(const scope_strip_cell_t *c);

/* Paint one row (ch 0 = CH1 at SCOPE_STRIP_Y, 1 = CH2 below it). `cells`
 * limits how many of the four are painted: the mask readout takes the right
 * half of the CH2 row while a mask exists (scope_ui.c). */
void scope_strip_draw_row(uint8_t ch, const scope_strip_input_t *in,
                          uint8_t cells, const theme_t *th);

/* Number formatters shared with the rest of the scope UI. Integer math:
 * the firmware links newlib-nano without float printf. */
void scope_fmt_volts(char *b, unsigned n, float v);
void scope_fmt_hz(char *b, unsigned n, float hz);
void scope_fmt_seconds(char *b, unsigned n, float s);
/* scope_fmt_volts() with a sign: "-250mV", "1.20V". A value that rounds to
 * zero reads "0mV", never "-0mV". */
void scope_fmt_volts_signed(char *b, unsigned n, float v);
/* The trigger level (q4: sixteenths of an ADC code, trig_level.h) in volts
 * about 0 V, which is at `zero_q4` (TRIG_LEVEL_ZERO_CODE * 16 plus the
 * source's vertical position), at `v_per_count` volts per count (scope_cal_volts_per_count() of
 * the trigger source: probe included). With no gain (v_per_count <= 0) it
 * falls back to the code, "code 156" or "156.50", because scope_cal.h forbids
 * inventing a number. `prefix` goes in front of either form. (#146) */
void scope_fmt_trig_level(char *b, unsigned n, const char *prefix,
                          int32_t q4, int32_t zero_q4, float v_per_count);

#endif /* SCOPE_STRIP_MODULE_H */
