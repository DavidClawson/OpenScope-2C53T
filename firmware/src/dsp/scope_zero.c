/* See scope_zero.h. */
#include "scope_zero.h"

static uint16_t half(const uint8_t *page, uint32_t off, uint8_t ch)
{
    const uint32_t w = (uint32_t)page[off] | ((uint32_t)page[off + 1] << 8) |
                       ((uint32_t)page[off + 2] << 16) | ((uint32_t)page[off + 3] << 24);
    return (uint16_t)(ch ? (w >> 16) : (w & 0xFFFFu));
}

bool scope_zero_level_code(const uint8_t *page, uint8_t ch, uint8_t range,
                           int level, uint16_t *code)
{
    if (page == 0 || ch > 1u || range >= SCOPE_ZERO_RANGES || code == 0)
        return false;
    const uint16_t base  = half(page, SCOPE_ZERO_BASE_OFF + 4u * range, ch);
    const uint16_t upper = half(page, SCOPE_ZERO_UPPER_OFF + 4u * range, ch);
    if (base == 0u || upper > 4095u || upper <= base)
        return false;
    const int span = (int)upper - (int)base;
    if (span < 800 || span > 2400)
        return false;
    if (level < -100) level = -100;
    if (level > 100)  level = 100;
    /* Stock's float formula, in integers, rounded to nearest. */
    const int c = (int)base + (span * (level + 100) + 100) / 200;
    *code = (uint16_t)(c > 4095 ? 4095 : c);
    return true;
}
