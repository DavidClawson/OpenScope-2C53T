/*
 * OpenScope 2C53T - signal generator output (GEN jack). See dac_output.h.
 */

#include "dac_output.h"
#include "at32f403a_407.h"

/* DAC control, channel 2 half (bits 16-31). Channel 1's half belongs to
 * scope_trigger.c, so every write here keeps it. */
#define DAC2_EN        (1u << 16)
#define DAC2_TRIG_EN   (1u << 18)
#define DAC2_TRIG_TMR7 (2u << 19)
#define DAC2_DMA_EN    (1u << 28)
#define DAC2_MASK      0xFFFF0000u

static uint16_t dac_buffer[DAC_BUFFER_SIZE];

/* The other half of this register is written from other tasks, so the
 * read-modify-write must not be interrupted. */
static void dac2_ctrl(uint32_t bits)
{
    uint32_t pm = __get_PRIMASK();
    __disable_irq();
    DAC->ctrl = (DAC->ctrl & ~DAC2_MASK) | bits;
    __set_PRIMASK(pm);
}

void dac_output_init(void)
{
    crm_periph_clock_enable(CRM_DMA2_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_DAC_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_TMR7_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOA_PERIPH_CLOCK, TRUE);

    gpio_init_type gpio_cfg;
    gpio_default_para_init(&gpio_cfg);
    gpio_cfg.gpio_pins = GPIO_PINS_5;
    gpio_cfg.gpio_mode = GPIO_MODE_ANALOG;
    gpio_init(GPIOA, &gpio_cfg);

    DMA2_CHANNEL4->ctrl  = 0;
    DMA2_CHANNEL4->paddr = (uint32_t)&DAC->d2dth12r;
    DMA2_CHANNEL4->maddr = (uint32_t)dac_buffer;
    DMA2_CHANNEL4->ctrl =
        (1u << 4)  |  /* memory to peripheral */
        (1u << 5)  |  /* circular */
        (1u << 7)  |  /* memory address increments */
        (1u << 8)  |  /* 16-bit peripheral */
        (1u << 10) |  /* 16-bit memory */
        (2u << 12);   /* high priority */

    TMR7->ctrl1 = 0;
    TMR7->ctrl2_bit.ptos = 2;   /* trigger output = update event */

    dac_output_stop();
}

void dac_output_pause(void)
{
    TMR7->ctrl1_bit.tmren = 0;
    DMA2_CHANNEL4->ctrl_bit.chen = 0;
}

void dac_output_start(uint16_t samples, uint16_t div, uint16_t pr)
{
    dac_output_pause();
    if (samples < 1u || samples > DAC_BUFFER_SIZE) return;

    DMA2_CHANNEL4->dtcnt = samples;
    DMA2_CHANNEL4->ctrl_bit.chen = 1;
    dac2_ctrl(DAC2_EN | DAC2_TRIG_EN | DAC2_TRIG_TMR7 | DAC2_DMA_EN);

    TMR7->div = div;
    TMR7->pr  = pr;
    TMR7->swevt_bit.ovfswtr = 1;    /* load div and pr now */
    TMR7->ctrl1_bit.tmren = 1;
}

void dac_output_stop(void)
{
    dac_output_pause();
    /* Without a trigger, the DAC takes a new code as soon as it is written. */
    dac2_ctrl(DAC2_EN);
    DAC->d2dth12r = 0;
}

uint16_t *dac_output_get_buffer(void)
{
    return dac_buffer;
}
