/*
 * Trigger level arithmetic (2026-12-18).
 *
 * The level the FPGA compares with is an ADC code. Here it is in sixteenths of
 * a code ("q4": 128.25 is 2052), because our own FPGA design can trigger
 * between two codes while it averages. Everything else takes whole codes.
 *
 * Saved settings and `fpga scope level` hold it as `rows`, -100..100 screen
 * rows about TRIG_LEVEL_ZERO_CODE (0 V), 1.5 codes each. `fine` is what is left over, in
 * sixteenths, so a level saved before this existed (fine = 0) means the same.
 */
#ifndef TRIG_LEVEL_H
#define TRIG_LEVEL_H

#include <stdbool.h>
#include <stdint.h>
#include "scope_zero.h"

/* The FPGA fires where the record crosses (reg 0x08 code - 28), EXP-55/56
 * (fpga.h's FPGA_ADC_OFFSET). Level 0 is the code that fires at 0 V: until
 * 2026-12-29 it was code 128, which fires at record 100, and once the zero
 * moved 0 V to record 128 that put level 0 28 counts (about 1.1 div) under
 * the trace. */
#define TRIG_LEVEL_FIRE_OFFSET 28
#define TRIG_LEVEL_ZERO_CODE   (SCOPE_ZERO_RECORD + TRIG_LEVEL_FIRE_OFFSET)

/* Code 28 fires at record 0, the lowest value a record holds (it is the ADC
 * less 28, clamped). Lower codes fire on samples that are drawn railed, and
 * with level 0 at code 156 the rows no longer reach them (-100 rows is code 4). */
#define TRIG_LEVEL_Q4_MIN  (TRIG_LEVEL_FIRE_OFFSET * 16)
#define TRIG_LEVEL_Q4_MAX  (254 * 16)

int32_t trig_level_q4(int rows, uint8_t fine);
void    trig_level_split(int32_t q4, int16_t *rows, uint8_t *fine);
/* The first whole code at or above it: where a sample without a fraction
 * counts as above the level. */
uint8_t trig_level_code(int32_t q4);
/* One key press or repeat. Starts at one code, or at 1/8 code with `fine`, and
 * doubles every four events while the key is held, up to 8 codes. Big steps
 * land on round levels counted from 0 V. */
typedef struct { uint32_t last_ms; int8_t dir; uint8_t n; } trig_level_run_t;
int32_t trig_level_step(trig_level_run_t *run, int32_t q4, int dir, bool fine, uint32_t now_ms);

/* The same about a 0 V at zero_q4 (sixteenths) instead of code 156: the
 * vertical position (#146) moves a channel's 0 V. Only the wire's code is
 * clamped (TRIG_LEVEL_Q4_MIN..MAX); rows still span +-100 about the zero, so
 * the split clamps a level they cannot say to their end. */
int32_t trig_level_q4_at(int rows, uint8_t fine, int32_t zero_q4);
void    trig_level_split_at(int32_t q4, int32_t zero_q4, int16_t *rows, uint8_t *fine);
int32_t trig_level_step_at(trig_level_run_t *run, int32_t q4, int dir, bool fine, uint32_t now_ms,
                           int32_t zero_q4);

#endif
