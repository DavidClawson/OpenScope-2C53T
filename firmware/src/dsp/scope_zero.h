/*
 * The vertical zero: the offset reference code (DAC1 for CH1, TMR13 for CH2)
 * that puts 0 V on the plot's centre line, ADC record 128, from the unit's
 * own factory calibration page (MCU flash 0x08006000).
 *
 * The page holds, per channel and range, a (baseline, upper) pair, and stock
 * turns a level -100..+100 into a code with
 *     code = (upper - baseline) / 200 * (level + 100) + baseline
 * (FUN_080018A4 / FUN_08001A58; layout in factory_cal_truth_2026-08-14.md
 * § Correction 2026-08-25: LE32 words, bits 0-15 CH1, 16-31 CH2, baselines
 * at page+0x038, uppers at page+0x0B0, 4 bytes a range, bank 0 first).
 *
 * Level 0 puts 0 V at record 100 (= raw ADC 128 less the FPGA's 28-count
 * offset). Our plot centres record 128, i.e. level +28. Bench, unit #1,
 * 2026-12-29: the codes this gives put 0 V within +-0.04 div of the centre
 * line on ranges 3-9 of both channels (0.11, 0.27, 0.55 div low on ranges
 * 2, 1, 0), and match what the `fpga scope center` servo finds on a 0 V
 * input within 10 codes on ranges 3-9. The boot's fixed 2048/2544 left 0 V
 * 3 div low on CH1 and 0.9 div low on CH2.
 *
 * Bank 0 only: stock picks banks 1/2 at its fastest timebases, and nothing
 * here has measured whether that matters on ours. Pure C, host-tested in
 * tests/test_scope_zero.c.
 */
#ifndef SCOPE_ZERO_H
#define SCOPE_ZERO_H

#include <stdbool.h>
#include <stdint.h>

#define SCOPE_ZERO_RANGES      10u
#define SCOPE_ZERO_LEVEL       28      /* record 128 = stock level +28 */
/* The record value 0 V sits at once the references are armed: stock's
 * level 0 is record 100 (ADC 128 less the FPGA's 28), and each level step
 * is one count. The screen's centre line and the trigger level's 0 both
 * come from this. */
#define SCOPE_ZERO_RECORD      (100 + SCOPE_ZERO_LEVEL)
#define SCOPE_ZERO_BASE_OFF    0x038u
#define SCOPE_ZERO_UPPER_OFF   0x0B0u
#define SCOPE_ZERO_PAGE_MIN    (SCOPE_ZERO_UPPER_OFF + 4u * SCOPE_ZERO_RANGES)  /* bytes read */

/* The reference code for `level` (-100..100) on channel ch (0 CH1, 1 CH2)
 * and range 0..9, from a page image. False, with *code untouched, when the
 * pair is not plausible calibration: erased (0xFFFF), zero, reversed, or a
 * span outside 800..2400 codes (every unit dumped so far spans ~1590). */
bool scope_zero_level_code(const uint8_t *page, uint8_t ch, uint8_t range,
                           int level, uint16_t *code);

/* The same at SCOPE_ZERO_LEVEL: 0 V on the centre line. */
static inline bool scope_zero_code(const uint8_t *page, uint8_t ch, uint8_t range, uint16_t *code)
{
    return scope_zero_level_code(page, ch, range, SCOPE_ZERO_LEVEL, code);
}

/* Vertical position (#146): 0 V at record SCOPE_ZERO_RECORD + p, i.e. stock
 * level SCOPE_ZERO_LEVEL + p, one record count a level step (the +28 that
 * centres 0 V is the same assumption, bench-checked on ranges 3-9). The
 * fixed-scale plot keeps record 128 on the band's middle, so the trace and
 * its ground marker move up by p counts. The formula's level range sets the
 * limits: 0 V from record 0 up to record 200. */
#define SCOPE_VPOS_MIN  (-100 - SCOPE_ZERO_LEVEL)
#define SCOPE_VPOS_MAX  (100 - SCOPE_ZERO_LEVEL)

static inline int scope_vpos_clamp(int p)
{
    return p < SCOPE_VPOS_MIN ? SCOPE_VPOS_MIN : p > SCOPE_VPOS_MAX ? SCOPE_VPOS_MAX : p;
}

/* One UP/DOWN press: a fifth of a division (counts_per_div / 5, at least one
 * count), landing on multiples of that step counted from 0 so the centre is
 * always reachable. counts_per_div <= 0 (no gain) steps one count. */
int scope_vpos_step(int p, int dir, float counts_per_div);

/* p in tenths of a division, rounded to nearest (0 without a gain). */
int scope_vpos_tenths(int p, float counts_per_div);

#endif
