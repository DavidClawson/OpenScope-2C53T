/*
 * OpenScope 2C53T - Scope Trigger Comparator DAC
 * See scope_trigger.h for the stock-equivalence rationale.
 */

#include "scope_trigger.h"
#include "scope_zero.h"
#include <stdbool.h>
#include "at32f403a_407.h"

/* DAC peripheral registers (AT32F403A, base 0x40007400 — STM32F1-compatible).
 * Stock writes these exact addresses in FUN_080018a4. */
#define DAC_CTRL     (*(volatile uint32_t *)0x40007400)  /* control */
#define DAC_SWTRG    (*(volatile uint32_t *)0x40007404)  /* software trigger */
#define DAC_DHR12R1  (*(volatile uint32_t *)0x40007408)  /* CH1 12-bit right-aligned */

/* DAC_CTRL bit fields (channel 1) */
#define DAC_D1EN     (1u << 0)   /* DAC1 enable */
#define DAC_D1BOFF   (1u << 1)   /* CH1 output buffer DISABLE — stock keeps it
                                    CLEAR (buffer ON); do not set (see init) */
#define DAC_D1TEN    (1u << 2)   /* CH1 trigger enable */
#define DAC_D1TSEL_SW (7u << 3)  /* CH1 trigger source = software (0b111) */

/* Number of voltage ranges (stock switch in FUN_080018a4 spans cases 0..9). */
#define SCOPE_TRIG_RANGES 10

/*
 * PLACEHOLDER per-range cal table (factory cal unrecoverable — see header).
 * Full-scale linear: base=0, upper=4095 for every range, so
 *   level -100 -> 0,  level 0 -> ~2047 (mid),  level +100 -> 4095.
 * This makes the formula trivially verifiable on a scope and is replaced once a
 * real per-range calibration is regenerated.
 */
static const uint16_t cal_base[SCOPE_TRIG_RANGES] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
};
static const uint16_t cal_upper[SCOPE_TRIG_RANGES] = {
    4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095,
};

/* Stock divisor constant (float @0x08001a54 in APP_2C53T_V1.2.0 = 200.0f). */
#define TRIG_DIVISOR 200.0f

static volatile uint16_t last_code = 0;
static volatile uint8_t  inited = 0;

void scope_trigger_dac_init(void)
{
    /* DAC + GPIOA clocks (dac_output_init() enables them too). */
    crm_periph_clock_enable(CRM_DAC_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOA_PERIPH_CLOCK, TRUE);

    /* PA4 = DAC1 output, analog mode. */
    gpio_init_type gpio_cfg;
    gpio_default_para_init(&gpio_cfg);
    gpio_cfg.gpio_pins = GPIO_PINS_4;
    gpio_cfg.gpio_mode = GPIO_MODE_ANALOG;
    gpio_init(GPIOA, &gpio_cfg);

    /* CH1 control — stock's exact bring-up order (master_init +0x17F2,
     * 0x0802C23C-0x0802C26A, decoded by the ripcord session 2026-08-12):
     * TRSEL=software first, then TREN; wave-gen off, DMA off, and the output
     * buffer ENABLED (stock bic #0x02 — the previous D1BOFF here was a
     * faithfulness bug; stock's net CH1 CTRL is 0x3D, buffered). D1EN is set
     * LAST, in its own write, so the first software trigger cannot latch
     * against an unconfigured trigger select.
     * Channel 2's half is the signal generator's (dac_output.c), written from
     * another task: keep it, and don't let that write land in between. */
    uint32_t pm = __get_PRIMASK();
    __disable_irq();
    uint32_t ctrl = DAC_CTRL & 0xFFFF0000u;
    ctrl |= DAC_D1TSEL_SW | DAC_D1TEN;   /* trigger config, D1EN still clear */
    DAC_CTRL = ctrl;
    DAC_CTRL = ctrl | DAC_D1EN;          /* enable last (stock order) — 0x3D */
    __set_PRIMASK(pm);

    inited = 1;
}

/* The unit's factory calibration page (scope_zero.h). */
#define FACTORY_CAL_PAGE ((const uint8_t *)0x08006000u)

uint16_t scope_trigger_dac_compute(int range, int level)
{
    if (range < 0 || range >= SCOPE_TRIG_RANGES) range = 0;
    /* The unit's own pair when its page holds one (2026-12-29); the
     * placeholder below only when it does not. */
    uint16_t pc;
    if (scope_zero_level_code(FACTORY_CAL_PAGE, 0, (uint8_t)range, level, &pc))
        return pc;
    if (level < -100) level = -100;
    if (level >  100) level =  100;

    float upper = (float)cal_upper[range];
    float base  = (float)cal_base[range];
    /* Stock: ((upper - base) / 200.0) * (level + 100) + base */
    float dac = ((upper - base) / TRIG_DIVISOR) * (float)(level + 100) + base;

    if (dac < 0.0f)    dac = 0.0f;
    if (dac > 4095.0f) dac = 4095.0f;
    return (uint16_t)dac & 0x0FFF;
}

void scope_trigger_dac_raw(uint16_t code)
{
    /* Re-init if the CH1 control bits are not ours — `inited` alone is a
     * one-shot latch, so if anything else has
     * re-owned DAC1 since, a bare DHR write would land on a channel that is
     * no longer software-triggered/enabled. Checking the register makes
     * every caller (incl. the warmtest timeout re-arm) self-healing. */
    if (!inited || (DAC_CTRL & 0x0000FFFFu) !=
                   (DAC_D1TSEL_SW | DAC_D1TEN | DAC_D1EN))
        scope_trigger_dac_init();
    code &= 0x0FFF;
    /* Faithful to stock: preserve upper bits of DHR12R1, then software-trigger. */
    DAC_DHR12R1 = (DAC_DHR12R1 & 0xFFFFF000u) | code;
    DAC_SWTRG |= 1u;
    last_code = code;
}

void scope_trigger_dac_set(int range, int level)
{
    scope_trigger_dac_raw(scope_trigger_dac_compute(range, level));
}

uint16_t scope_trigger_dac_last(void)
{
    return last_code;
}

/* ── CH2 trigger reference: TMR13 CH1 PWM-DAC ────────────────────────────────
 * TMR13 base 0x40001C00 (register offsets confirmed against at32f403a_407_tmr.h).
 * Values from stock master_init 0x0802B0FE..0x0802B34E; see scope_trigger.h. */
#define TMR13_CTRL1  (*(volatile uint32_t *)0x40001C00)  /* CEN = bit0 */
#define TMR13_SWEVT  (*(volatile uint32_t *)0x40001C14)  /* OVFSWTR/UG = bit0 */
#define TMR13_CM1    (*(volatile uint32_t *)0x40001C18)  /* CH1 mode: OCM[6:4] */
#define TMR13_CCTRL  (*(volatile uint32_t *)0x40001C20)  /* C1EN=bit0, C1P=bit1 */
#define TMR13_DIV    (*(volatile uint32_t *)0x40001C28)  /* prescaler */
#define TMR13_PR     (*(volatile uint32_t *)0x40001C2C)  /* period / ARR */
#define TMR13_C1DT   (*(volatile uint32_t *)0x40001C34)  /* CH1 compare (duty) */

#define TMR13_ARR       4094u    /* stock 0xFFE — 4095-count period */
#define TMR13_OCM_PWM   0x70u    /* CM1[6:4] = 0b111 (stock orr #0x70) */
#define TMR13_CC_EN_P   0x03u    /* CCTRL C1EN|C1P (stock orr #3) */

static volatile uint16_t ch2_last_code = 0;
static volatile uint8_t  ch2_inited = 0;

void scope_trigger_ch2_init(void)
{
    crm_periph_clock_enable(CRM_TMR13_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOA_PERIPH_CLOCK, TRUE);

    /* PA6 = TMR13_CH1 output, AF push-pull. tmr13_mux left 0 (stock never writes
     * IOMUX remap2 — verified: no 0x4001001C literal in the image). */
    gpio_init_type gpio_cfg;
    gpio_default_para_init(&gpio_cfg);
    gpio_cfg.gpio_pins = GPIO_PINS_6;
    gpio_cfg.gpio_mode = GPIO_MODE_MUX;
    gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    gpio_init(GPIOA, &gpio_cfg);

    /* Timebase: PSC=0 (÷1), ARR=4094. PWM freq = TMR13clk / (ARR+1). */
    TMR13_DIV = 0;
    TMR13_PR  = TMR13_ARR;
    /* CH1 as PWM output: OCM=0b111, CC1S=00 (output). Preserve other bits. */
    TMR13_CM1 = (TMR13_CM1 & ~0x7Fu) | TMR13_OCM_PWM;
    /* Channel output enable + polarity (stock: active-low). */
    TMR13_CCTRL = (TMR13_CCTRL & ~0x3u) | TMR13_CC_EN_P;
    /* Latch PSC/ARR via an update event, then run the counter. */
    TMR13_SWEVT |= 1u;
    TMR13_CTRL1 |= 1u;

    ch2_inited = 1;
}

void scope_trigger_ch2_raw(uint16_t code)
{
    if (!ch2_inited || (TMR13_CTRL1 & 1u) == 0u)
        scope_trigger_ch2_init();
    code &= 0x0FFF;                 /* same 0..4095 domain as DAC1 */
    TMR13_C1DT = code;             /* duty = code / (ARR+1) */
    ch2_last_code = code;
}

void scope_trigger_ch2_set(int range, int level)
{
    /* Same cal formula as CH1 (ripcord contract 38), on CH2's half of the
     * page; the placeholder only without one. */
    uint16_t pc;
    if (range >= 0 && range < SCOPE_TRIG_RANGES &&
        scope_zero_level_code(FACTORY_CAL_PAGE, 1, (uint8_t)range, level, &pc))
        scope_trigger_ch2_raw(pc);
    else
        scope_trigger_ch2_raw(scope_trigger_dac_compute(range, level));
}

/* 0 V on the centre line for this channel and range (scope_zero.h): the
 * unit's factory page at level +28 (+ the vertical position), or the fixed boot arm (DAC1 2048, TMR13
 * 2544) when the page holds no plausible pair. */
static uint8_t zero_from_page[2];
static int16_t zero_pos[2];

void scope_zero_set_pos(uint8_t ch, int p) { zero_pos[ch ? 1 : 0] = (int16_t)scope_vpos_clamp(p); }
int  scope_zero_pos(uint8_t ch)            { return zero_pos[ch ? 1 : 0]; }

uint16_t scope_zero_arm(uint8_t ch, uint8_t range)
{
    uint16_t code;
    const bool ok = scope_zero_level_code(FACTORY_CAL_PAGE, ch ? 1u : 0u, range,
                                          SCOPE_ZERO_LEVEL + zero_pos[ch ? 1 : 0], &code);
    if (!ok)
        code = ch ? SCOPE_ZERO_FALLBACK_CH2 : SCOPE_ZERO_FALLBACK_CH1;
    zero_from_page[ch ? 1 : 0] = ok ? 1u : 0u;
    if (ch)
        scope_trigger_ch2_raw(code);
    else
        scope_trigger_dac_raw(code);
    return code;
}

bool scope_zero_from_page(uint8_t ch)
{
    return zero_from_page[ch ? 1 : 0] != 0u;
}

uint16_t scope_trigger_ch2_last(void)
{
    return ch2_last_code;
}
