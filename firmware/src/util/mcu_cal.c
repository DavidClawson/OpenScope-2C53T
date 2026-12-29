/*
 * mcu_cal.c - see mcu_cal.h. Read-only decode of the factory offset-DAC
 * calibration page; no writes, no side effects, no FreeRTOS calls, so it
 * is safe anywhere including pre-scheduler diagnostics.
 */

#include "mcu_cal.h"

#define MCU_CAL_LIVE_PAGE ((const volatile uint8_t *)MCU_CAL_PAGE_BASE)

static uint32_t cal_word(const volatile uint8_t *page, uint32_t i)
{
    const volatile uint8_t *p = page + MCU_CAL_OFF + 4u * i;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void raw_pair(const volatile uint8_t *page, uint8_t ch,
                     uint8_t bank, uint8_t range,
                     uint16_t *base, uint16_t *upper)
{
    uint32_t idx    = (uint32_t)bank * MCU_CAL_RANGES + range;
    uint32_t w_base = cal_word(page, idx);
    uint32_t w_up   = cal_word(page, 30u + idx);
    if (ch == 1u) {
        *base  = (uint16_t)(w_base & 0xFFFFu);
        *upper = (uint16_t)(w_up & 0xFFFFu);
    } else {
        *base  = (uint16_t)(w_base >> 16);
        *upper = (uint16_t)(w_up >> 16);
    }
}

static bool pair_in_range(uint16_t base, uint16_t upper)
{
    if (base == 0u || base > MCU_CAL_CODE_MAX)
        return false;
    if (upper == 0u || upper > MCU_CAL_CODE_MAX)
        return false;
    if (upper <= base)
        return false;
    uint16_t span = (uint16_t)(upper - base);
    return span >= MCU_CAL_SPAN_MIN && span <= MCU_CAL_SPAN_MAX;
}

static uint16_t abs_diff16(uint16_t a, uint16_t b)
{
    return (a > b) ? (uint16_t)(a - b) : (uint16_t)(b - a);
}

static uint16_t median3(uint16_t a, uint16_t b, uint16_t c)
{
    if (a > b) { uint16_t t = a; a = b; b = t; }
    if (b > c) { uint16_t t = b; b = c; c = t; }
    if (a > b) { uint16_t t = a; a = b; b = t; }
    return b;
}

mcu_cal_status_t mcu_cal_status_from(const volatile uint8_t *page)
{
    if (page == 0)
        return MCU_CAL_NO_PAGE;
    uint8_t sig = page[0];
    if (sig != MCU_CAL_SIG && sig != MCU_CAL_SIG_RESET)
        return MCU_CAL_NO_PAGE;
    uint16_t sentinel = (uint16_t)(cal_word(page, MCU_CAL_WORDS - 1u) >> 16);
    if (sentinel == MCU_CAL_SENTINEL || sentinel == 0u)
        return MCU_CAL_NO_TABLE;
    return MCU_CAL_OK;
}

bool mcu_cal_offset_pair_from(const volatile uint8_t *page,
                              uint8_t ch, uint8_t bank, uint8_t range,
                              uint16_t *base, uint16_t *upper)
{
    if ((ch != 1u && ch != 2u) || bank >= MCU_CAL_BANKS ||
        range >= MCU_CAL_RANGES || base == 0 || upper == 0)
        return false;
    if (mcu_cal_status_from(page) != MCU_CAL_OK)
        return false;

    uint16_t b, u;
    raw_pair(page, ch, bank, range, &b, &u);
    if (!pair_in_range(b, u))
        return false;

    /* Cross-bank sanity: catch entries whose span looks normal but whose
     * offset jumped far from the other banks on the same (ch, range). */
    uint16_t vb[MCU_CAL_BANKS], vu[MCU_CAL_BANKS];
    uint8_t n = 0;
    for (uint8_t bk = 0; bk < MCU_CAL_BANKS; bk++) {
        uint16_t tb, tu;
        raw_pair(page, ch, bk, range, &tb, &tu);
        if (pair_in_range(tb, tu)) {
            vb[n] = tb;
            vu[n] = tu;
            n++;
        }
    }
    if (n == 3u) {
        uint16_t mb = median3(vb[0], vb[1], vb[2]);
        uint16_t mu = median3(vu[0], vu[1], vu[2]);
        if (abs_diff16(b, mb) > MCU_CAL_CROSS_BANK_MAX ||
            abs_diff16(u, mu) > MCU_CAL_CROSS_BANK_MAX)
            return false;
    } else if (n == 2u) {
        if (abs_diff16(vb[0], vb[1]) > MCU_CAL_CROSS_BANK_MAX ||
            abs_diff16(vu[0], vu[1]) > MCU_CAL_CROSS_BANK_MAX)
            return false;
    }

    *base  = b;
    *upper = u;
    return true;
}

mcu_cal_status_t mcu_cal_status(void)
{
    return mcu_cal_status_from(MCU_CAL_LIVE_PAGE);
}

bool mcu_cal_offset_pair(uint8_t ch, uint8_t bank, uint8_t range,
                         uint16_t *base, uint16_t *upper)
{
    return mcu_cal_offset_pair_from(MCU_CAL_LIVE_PAGE, ch, bank, range,
                                    base, upper);
}
