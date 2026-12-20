/*
 * OpenScope 2C53T - signal generator output (GEN jack)
 *
 * The GEN jack is driven by DAC2 on PA5, clocked by TMR7 and fed by DMA2
 * channel 4, as in stock. Found by mquerostudio and confirmed on a second unit
 * by deOliveira-R (issue #68). DAC1/PA4 is CH1's vertical offset
 * (scope_trigger.c) and is not touched here, so the generator can run while
 * the scope captures.
 *
 *   dac_buffer[] -> DMA2 CH4 -> DAC2 -> PA5 -> GEN
 *                                ^ TMR7 update
 */

#ifndef DAC_OUTPUT_H
#define DAC_OUTPUT_H

#include <stdint.h>
#include <stdbool.h>

/* Largest number of samples in one waveform cycle. */
#define DAC_BUFFER_SIZE  256

/* Set up PA5, DAC2, DMA2 CH4 and TMR7, and hold GEN at 0 V. Call once, before
 * the scheduler starts. */
void dac_output_init(void);

/* Stop the timer and DMA so the buffer can be refilled. GEN keeps its last
 * value. */
void dac_output_pause(void);

/* Play buffer[0..samples-1] over and over, one sample every
 * (div + 1) * (pr + 1) ticks of the 240 MHz timer clock. */
void dac_output_start(uint16_t samples, uint16_t div, uint16_t pr);

/* Stop and hold GEN at 0 V. With the DAC disabled, PA5 floats and the jack sits
 * near 3 V, which is not what "off" should mean. */
void dac_output_stop(void);

/* The buffer: DAC_BUFFER_SIZE codes, 0-4095. */
uint16_t *dac_output_get_buffer(void);

#endif /* DAC_OUTPUT_H */
