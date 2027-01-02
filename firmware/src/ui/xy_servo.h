/*
 * xy_servo: when the X-Y view may move a channel's offset DAC (#194).
 *
 * The X-Y view centres each channel by moving its offset reference (CH1 DAC1,
 * CH2 TMR13/PA6). One step moves the DAC by 5 counts per ADC code of error,
 * and on unit #1 one DAC count moves the record by 0.129 (CH1) / 0.125 (CH2)
 * ADC codes (2026-12-29), so a step corrects about 0.65 of the error. That
 * converges only if every step sees a record taken after the previous step
 * had settled.
 *
 * Until 2026-12-29 the view stepped on every redraw (about 5/s), whatever the
 * record. Records arrive about 3.5/s at 0x10, and the first one after a write
 * can predate it, so one record drove two or three steps: 1.3-2x the error,
 * and the channel swung between the rails. Stopped, the frozen record drove a
 * step on every redraw and wound the DAC to a rail.
 *
 * The rule here is the one `fpga scope center` uses: step only on a new
 * record, at least XY_SERVO_FRESH_COMMITS commits after the last write and at
 * least XY_SERVO_SETTLE_MS later. STOP holds the record, so the generation
 * does not move and nothing steps.
 *
 * Pure logic, no hardware: tests/test_xy_servo.c.
 */
#ifndef XY_SERVO_H
#define XY_SERVO_H

#include <stdbool.h>
#include <stdint.h>

#define XY_SERVO_TARGET        128   /* ADC mid-scale code */
#define XY_SERVO_DEADBAND      4     /* |error| up to this: leave the DAC */
#define XY_SERVO_GAIN          5     /* DAC counts per ADC code of error */
#define XY_SERVO_FRESH_COMMITS 2u    /* records after a write before the next step */
#define XY_SERVO_SETTLE_MS     350u  /* analog settle after a write (fpga scope center's floor) */

typedef struct {
    int      dac;        /* code in force, 0..4095 */
    uint32_t write_gen;  /* frame generation when the DAC was last written */
    uint32_t write_ms;
    uint32_t used_gen;   /* the record the last decision was made from */
    bool     used;       /* used_gen is valid */
} xy_servo_t;

/* The DAC was just written to `dac` (entering X-Y): the next step waits for
 * fresh records like any other write. */
void xy_servo_reset(xy_servo_t *s, int dac, uint32_t gen, uint32_t now_ms);

/* `mid` = the record's (min + max) / 2, `gen` = its frame generation (even:
 * a complete commit). Returns true when s->dac changed and must be written. */
bool xy_servo_step(xy_servo_t *s, int mid, uint32_t gen, uint32_t now_ms);

#endif
