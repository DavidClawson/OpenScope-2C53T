/*
 * mcu_cal.h - read-only decode of the factory offset-DAC calibration page.
 *
 * WHAT THIS IS
 * ------------
 * Per-device factory calibration lives in the MCU saved-config page at
 * 0x08006000 (see archive/factory_cal/README.md). The calibration region is
 * page offsets 0x038..0x127: 60 little-endian uint32 words,
 * word i = (B[i] << 16) | A[i], where A (CH1) and B (CH2) are each uint16[60]:
 *
 *   A[ 0..29]  CH1 offset DAC baselines  (3 banks x 10 ranges, RAM ms+0x260)
 *   A[30..59]  CH1 offset DAC uppers     (3 banks x 10 ranges, RAM ms+0x29C)
 *   B[ 0..29]  CH2 offset DAC baselines  (3 banks x 10 ranges, RAM ms+0x2D8)
 *   B[30..59]  CH2 offset DAC uppers     (3 banks x 10 ranges, RAM ms+0x314)
 *
 * Bank mapping (verified against stock 0x080089C2 and EXP-74):
 *   bank 0: timebase >= 0x05 (slow/normal timebases)
 *   bank 1: timebase == 0x04, or dual-channel fast timebases
 *   bank 2: timebase <= 0x03, single-channel interleaved regime
 *
 * Stock computes DAC = ((upper - base) / 200) * (pos + 100) + base
 * into DAC1 (PA4, CH1 vertical offset) and TMR13 C1DT (PA6, CH2 offset).
 *
 * SAFETY - read-only. Device paths read through a const volatile pointer;
 * nothing here can write flash.
 *
 * VALIDITY (stock 0x0802CD9A..0x0802CDA2, 0x0802D19E):
 *   - signature byte [0x00] is 0x55 (normal) or 0xAA (settings reset, cal kept)
 *   - sentinel B[59] is nonzero and != 0xFFFF
 *   - per-pair sanity: base and upper in 1..4095, upper > base, span within
 *     1580 +/- 60 codes, and within +/- 40 codes of the cross-bank median.
 */

#ifndef MCU_CAL_H
#define MCU_CAL_H

#include <stdbool.h>
#include <stdint.h>

/* Saved-config page base, same constant as cal_dump.h. */
#define MCU_CAL_PAGE_BASE       0x08006000u

/* Calibration region within the page. */
#define MCU_CAL_OFF             0x038u
#define MCU_CAL_WORDS           60u

/* Accepted signature bytes at page offset 0 (stock 0x0802CD9A / 0x0802CDA2). */
#define MCU_CAL_SIG             0x55u
#define MCU_CAL_SIG_RESET       0xAAu

/* Sentinel: B[59] (word 59 high half). 0xFFFF or 0 means "no table". */
#define MCU_CAL_SENTINEL        0xFFFFu

/* 3 timebase banks x 10 voltage ranges per channel. */
#define MCU_CAL_BANKS           3u
#define MCU_CAL_RANGES          10u

/* Per-pair sanity bounds (12-bit DAC domain, nominal span ~1580 codes). */
#define MCU_CAL_CODE_MAX        4095u
#define MCU_CAL_SPAN_MIN        1520u
#define MCU_CAL_SPAN_MAX        1640u
#define MCU_CAL_CROSS_BANK_MAX  40u

typedef enum {
    MCU_CAL_OK = 0,          /* page decoded, tables available         */
    MCU_CAL_NO_PAGE,         /* signature != 0x55 and != 0xAA          */
    MCU_CAL_NO_TABLE,        /* sentinel says stock rewrote defaults   */
} mcu_cal_status_t;

/* Pure buffer variants (also used by host tests on archived page dumps). */
mcu_cal_status_t mcu_cal_status_from(const volatile uint8_t *page);
bool mcu_cal_offset_pair_from(const volatile uint8_t *page,
                              uint8_t ch, uint8_t bank, uint8_t range,
                              uint16_t *base, uint16_t *upper);

/* Live MCU page variants (read 0x08006000 directly). */
mcu_cal_status_t mcu_cal_status(void);

/* CH1 (ch=1) or CH2 (ch=2) offset pair for bank 0..2 and range 0..9.
 * Returns false (leaving base and upper untouched) if the page is invalid,
 * parameters are out of range, or the entry fails range/span/cross-bank
 * sanity checks. */
bool mcu_cal_offset_pair(uint8_t ch, uint8_t bank, uint8_t range,
                         uint16_t *base, uint16_t *upper);

#endif /* MCU_CAL_H */
