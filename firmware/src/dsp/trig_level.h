/*
 * Trigger level arithmetic (2026-12-18).
 *
 * The level the FPGA compares with is an ADC code. Here it is in sixteenths of
 * a code ("q4": 128.25 is 2052), because our own FPGA design can trigger
 * between two codes while it averages. Everything else takes whole codes.
 *
 * Saved settings and `fpga scope level` hold it as `rows`, -100..100 screen
 * rows about mid-scale, 1.5 codes each. `fine` is what is left over, in
 * sixteenths, so a level saved before this existed (fine = 0) means the same.
 */
#ifndef TRIG_LEVEL_H
#define TRIG_LEVEL_H

#include <stdbool.h>
#include <stdint.h>

#define TRIG_LEVEL_Q4_MIN  (1 * 16)
#define TRIG_LEVEL_Q4_MAX  (254 * 16)

int32_t trig_level_q4(int rows, uint8_t fine);
void    trig_level_split(int32_t q4, int16_t *rows, uint8_t *fine);
/* The first whole code at or above it: where a sample without a fraction
 * counts as above the level. */
uint8_t trig_level_code(int32_t q4);
/* One key press or repeat. Starts at one code, or at 1/8 code with `fine`, and
 * doubles every four events while the key is held, up to 8 codes. */
typedef struct { uint32_t last_ms; int8_t dir; uint8_t n; } trig_level_run_t;
int32_t trig_level_step(trig_level_run_t *run, int32_t q4, int dir, bool fine, uint32_t now_ms);

#endif
