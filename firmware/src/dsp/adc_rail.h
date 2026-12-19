/*
 * OpenScope 2C53T - the ADC rails as they appear in a stored record.
 *
 * The acquisition stores raw - 28 (FPGA_ADC_OFFSET), clamped to 0..255, so a
 * record never holds the raw rails 0 and 255:
 *
 *   top     raw 255 is stored as 227. Exact, by construction. Unit #1 on an
 *           overdriven range 4 (1 kHz, 2 Vpp): 204 of 1024 samples flat at
 *           227, and the same ceiling in the clipped-input and CH2 gain tests
 *           (review of #112, 2026-12-15).
 *   bottom  the ADC's lowest code sits a little above the 28-code offset, so
 *           the flat bottom is stored as 1..3, not 0 (same session). 3 is
 *           the highest floor seen, on one unit.
 *
 * A sample at or past either value is on a rail: the trace there shows the
 * rail, not the signal. Testing for 0 and 255 instead never fired on
 * hardware (a clipped r4 trace printed Vpp 1.767 V).
 */
#ifndef ADC_RAIL_H
#define ADC_RAIL_H

#include <stdbool.h>
#include <stdint.h>

#define ADC_RAIL_HI 227u   /* 255 - 28 */
#define ADC_RAIL_LO 3u

static inline bool adc_on_rail(uint8_t v)
{
    return v <= ADC_RAIL_LO || v >= ADC_RAIL_HI;
}

#endif /* ADC_RAIL_H */
