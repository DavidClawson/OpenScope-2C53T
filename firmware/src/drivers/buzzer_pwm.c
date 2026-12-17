/*
 * OpenScope 2C53T - buzzer tone from TMR11 CH1 on PB9. See buzzer_pwm.h.
 */
#include "buzzer_pwm.h"

#ifndef EMULATOR_BUILD
#include "at32f403a_407.h"

/* TMR11 base 0x40015400; offsets as TMR13's in scope_trigger.c. Stock writes
 * the buzzer duty to 0x40015434 (C1DT), which pins the base. */
#define TMR11_CTRL1  (*(volatile uint32_t *)0x40015400)  /* CEN bit0, PRBEN bit7 */
#define TMR11_SWEVT  (*(volatile uint32_t *)0x40015414)  /* OVFSWTR bit0 */
#define TMR11_CM1    (*(volatile uint32_t *)0x40015418)  /* C1OCTRL[6:4], C1OBEN bit3 */
#define TMR11_CCTRL  (*(volatile uint32_t *)0x40015420)  /* C1EN bit0, C1P bit1 */
#define TMR11_DIV    (*(volatile uint32_t *)0x40015428)  /* prescaler */
#define TMR11_PR     (*(volatile uint32_t *)0x4001542C)  /* period */
#define TMR11_C1DT   (*(volatile uint32_t *)0x40015434)  /* CH1 compare */

#define TMR11_OCM_PWM1  0x60u    /* C1OCTRL = 0b110: high while CNT < C1DT */
#define TMR11_OC_BUF    0x08u    /* C1DT buffered: retunes land on a period edge */
#define TMR11_PR_BUF    0x80u    /* period buffered, likewise */
#define BUZZER_COUNT_HZ 1000000u
#endif

static uint32_t s_hz;
static uint32_t s_duty;
static uint8_t  s_ready;

void buzzer_pwm_init(void)
{
#ifndef EMULATOR_BUILD
    crm_periph_clock_enable(CRM_TMR11_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOB_PERIPH_CLOCK, TRUE);

    /* The timer clock is APB2's, doubled when APB2 is divided (it is /2 at
     * 240 MHz SYSCLK, so TMR11 counts at 240 MHz before the prescaler). */
    crm_clocks_freq_type clk;
    crm_clocks_freq_get(&clk);
    uint32_t tmr_clk = clk.apb2_freq;
    if (CRM->cfg_bit.apb2div >= 4u)
        tmr_clk *= 2u;

    TMR11_CTRL1 = 0;
    TMR11_DIV   = tmr_clk / BUZZER_COUNT_HZ - 1u;
    TMR11_PR    = BUZZER_COUNT_HZ / 2000u - 1u;
    TMR11_C1DT  = 0;                                   /* silent */
    TMR11_CM1   = (TMR11_CM1 & ~0x7Fu) | TMR11_OCM_PWM1 | TMR11_OC_BUF;
    TMR11_CCTRL = (TMR11_CCTRL & ~0x3u) | 0x1u;        /* C1EN, active high */
    TMR11_SWEVT = 1u;                                  /* load DIV/PR now */
    TMR11_CTRL1 = TMR11_PR_BUF | 1u;

    /* PB9 = TMR11_CH1 with no remap (stock sets PB8/PB9 up as AF push-pull
     * together, no IOMUX write). Done after the timer is silent, so the pin
     * goes from the GPIO LOW straight to a LOW compare output. */
    gpio_init_type cfg;
    gpio_default_para_init(&cfg);
    cfg.gpio_pins = GPIO_PINS_9;
    cfg.gpio_mode = GPIO_MODE_MUX;
    cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_MODERATE;
    gpio_init(GPIOB, &cfg);
#endif
    s_hz = 0;
    s_duty = 0;
    s_ready = 1;
}

void buzzer_pwm_set(uint32_t hz, uint32_t duty_pct)
{
    if (!s_ready)
        buzzer_pwm_init();
    if (hz == 0u || duty_pct == 0u) {
        buzzer_pwm_off();
        return;
    }
    if (hz < BUZZER_HZ_MIN) hz = BUZZER_HZ_MIN;
    if (hz > BUZZER_HZ_MAX) hz = BUZZER_HZ_MAX;
    if (duty_pct > BUZZER_DUTY_MAX) duty_pct = BUZZER_DUTY_MAX;

#ifndef EMULATOR_BUILD
    uint32_t period = (BUZZER_COUNT_HZ + hz / 2u) / hz;   /* counts, rounded */
    TMR11_PR   = period - 1u;
    TMR11_C1DT = period * duty_pct / 100u;
    s_hz = (BUZZER_COUNT_HZ + period / 2u) / period;
#else
    s_hz = hz;
#endif
    s_duty = duty_pct;
}

void buzzer_pwm_off(void)
{
#ifndef EMULATOR_BUILD
    if (s_ready)
        TMR11_C1DT = 0;
#endif
    s_hz = 0;
    s_duty = 0;
}

void buzzer_pwm_get(uint32_t *hz, uint32_t *duty_pct)
{
    if (hz) *hz = s_hz;
    if (duty_pct) *duty_pct = s_duty;
}
