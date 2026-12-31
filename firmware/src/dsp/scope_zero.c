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

static int vpos_unit(float counts_per_div)
{
    const int u = (int)(counts_per_div / 5.0f + 0.5f);
    return u < 1 ? 1 : u;
}

int scope_vpos_step(int p, int dir, float counts_per_div)
{
    const int u = vpos_unit(counts_per_div);
    /* floor(p / u) for either sign */
    const int k = p >= 0 ? p / u : -((-p + u - 1) / u);
    int n;
    if (dir > 0)      n = (k + 1) * u;
    else if (dir < 0) n = (p == k * u ? k - 1 : k) * u;
    else              n = p;
    return scope_vpos_clamp(n);
}

int scope_vpos_tenths(int p, float counts_per_div)
{
    if (counts_per_div <= 0.0f) return 0;
    const float t = (float)p * 10.0f / counts_per_div;
    return (int)(t >= 0.0f ? t + 0.5f : t - 0.5f);
}
