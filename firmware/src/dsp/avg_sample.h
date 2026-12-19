/*
 * OpenScope 2C53T - samples finer than one ADC count (FPGA averaging, M69)
 *
 * With averaging on, our FPGA sends each sample as a mean in 8.8 fixed point:
 * the whole count in the usual record, the fraction in a second read. The
 * record keeps the ROUNDED count, so every user of 8-bit samples still works;
 * next to it goes a signed correction: value = count + frac / 256.
 */
#ifndef AVG_SAMPLE_H
#define AVG_SAMPLE_H

#include <stdint.h>

/* *count: the whole part, already shifted to record units and clamped at 0.
 * lo: the FPGA's fraction byte. A sample clamped at 0 has no fraction. */
static inline void avg_apply(volatile uint8_t *count, int8_t *frac, uint8_t lo)
{
    if (*count == 0u) { *frac = 0; return; }
    if (lo >= 128u && *count < 255u) *count = (uint8_t)(*count + 1u);
    *frac = (lo >= 128u) ? (int8_t)((int)lo - 256) : (int8_t)lo;
}

/* Sample i in 1/256 counts; frac may be NULL (a plain 8-bit record). */
static inline int32_t avg_fine(const volatile uint8_t *rec, const volatile int8_t *frac, uint32_t i)
{
    return (int32_t)rec[i] * 256 + (frac ? (int32_t)frac[i] : 0);
}

#endif /* AVG_SAMPLE_H */
