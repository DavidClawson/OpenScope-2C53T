/*
 * Trigger position (M68, 2026-12-18): where the trigger sits relative to the
 * screen, and what our own FPGA design has to record for that.
 *
 * `tx` is the screen column of the trigger, 0..319 on the glass, one sample
 * per column. Outside that the trigger is off the screen: tx < 0 looks at what
 * came after it (a delay), tx > 319 at what came before. The distance people
 * think in is d = 160 - tx: the middle of the screen is d samples after the
 * trigger.
 *
 * The FPGA takes N (reg 0x0B), the samples from the trigger to the end of the
 * 1024-sample record, so the trigger is at index 1024 - N, which is negative
 * once N > 1024. Positions on the screen all use N = 512, as stock's records
 * do; moving the trigger there costs no new capture.
 */
#ifndef TRIG_POS_H
#define TRIG_POS_H

#include <stdbool.h>
#include <stdint.h>

#define TRIG_POS_CENTRE   160
#define TRIG_POS_X_MIN    8         /* on the screen, with the marker whole */
#define TRIG_POS_X_MAX    312
#define TRIG_POS_D_AFTER  57344     /* furthest look past the trigger, samples */
#define TRIG_POS_D_BEFORE 848       /* furthest look before it */
#define TRIG_POS_N_STOCK  512u

/* wide = this build's FPGA can record off-screen triggers. */
int32_t trig_pos_clamp(int32_t tx, bool wide);

/* One key press: dir +1 moves the trigger right. 16 columns near the middle,
 * then a quarter to an eighth of the distance, on a grid that retraces. */
int32_t trig_pos_step(int32_t tx, int dir, bool wide);

/* The column for a position set at sample rate fs_set, now at fs_now. On the
 * screen the column stays; off it the TIME from the trigger stays, so zooming
 * in on a late event keeps it there. Unknown rates (0) change nothing. */
int32_t trig_pos_at_rate(int32_t tx, float fs_set, float fs_now);

/* Reg 0x0B for a column: even, 16..57856. */
uint16_t trig_pos_samples_after(int32_t tx);

/* "12.80ms after trigger", for the middle of the screen. 24 bytes is enough. */
void trig_pos_label(int32_t tx, float sec_per_sample, char *out, uint32_t n);

#endif
