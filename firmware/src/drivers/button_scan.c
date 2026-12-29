/*
 * OpenScope 2C53T - Button Matrix Scan Driver
 *
 * Bidirectional 4x3 GPIO matrix + 3 passive buttons.
 * Extracted from stock firmware `input_and_housekeeping` at 0x08039188.
 * Hardware-confirmed on real FNIRSI 2C53T (2026-04-01).
 *
 * TMR3 ISR fires at 500Hz, scans all 15 buttons, debounces,
 * and sends confirmed presses to a FreeRTOS queue as button_id_t.
 *
 * See: reverse_engineering/analysis_v120/button_map_confirmed.md
 *      reverse_engineering/analysis_v120/button_scan_algorithm.md
 */

#include "button_scan.h"
#include "tap_hold.h"

/* ═══════════════════════════════════════════════════════════════════
 * Hardware-confirmed button bit → button_id_t mapping
 *
 * Bit indices from fulltest2.c hardware test (2026-04-01):
 *   0=POWER, 1=AUTO, 2=CH1, 3=MOVE, 4=SELECT, 5=TRIGGER,
 *   6=PRM(?), 7=CH2, 8=SAVE, 9=MENU, 10=UP, 11=DOWN,
 *   12=LEFT, 13=RIGHT, 14=PLAY/PAUSE
 * ═══════════════════════════════════════════════════════════════════ */

static const button_id_t bit_to_button[15] = {
    BTN_POWER,    /* bit 0:  PC8 passive */
    BTN_AUTO,     /* bit 1:  PE2 + PC10 */
    BTN_CH1,      /* bit 2:  PC5 + PC10 */
    BTN_MOVE,     /* bit 3:  PB0 + PA8 */
    BTN_SELECT,   /* bit 4:  PC5 + PA8 */
    BTN_TRIGGER,  /* bit 5:  PA7 + PA8 */
    BTN_PRM,      /* bit 6:  PB7 passive (active HIGH, pull-down) */
    BTN_CH2,      /* bit 7:  PA7 + PE3 */
    BTN_SAVE,     /* bit 8:  PB0 + PE3 */
    BTN_MENU,     /* bit 9:  PE2 + PE3 */
    BTN_UP,       /* bit 10: PC13 passive */
    BTN_DOWN,     /* bit 11: PC5 + PE3 */
    BTN_LEFT,     /* bit 12: PA7 + PC10 */
    BTN_RIGHT,    /* bit 13: PE2 + PA8 */
    BTN_OK,       /* bit 14: PB0 + PC10 (PLAY/PAUSE = OK in our UI) */
};

/* ═══════════════════════════════════════════════════════════════════
 * State
 * ═══════════════════════════════════════════════════════════════════ */

#define DEBOUNCE_CONFIRM  70   /* 140ms at 500Hz — short press */
#define REPEAT_INITIAL   250   /* 500ms after confirm before first repeat */
#define REPEAT_INTERVAL   75   /* 150ms between repeats (~6.7/sec) */
#define NUM_BUTTONS       15
#define MENU_BIT          9    /* bit_to_button[9] == BTN_MENU */

/* Buttons that auto-repeat when held (directional navigation) */
static const uint16_t repeat_mask =
    (1 << 10) |  /* BTN_UP */
    (1 << 11) |  /* BTN_DOWN */
    (1 << 12) |  /* BTN_LEFT */
    (1 << 13);   /* BTN_RIGHT */

static QueueHandle_t  s_button_queue = NULL;
static volatile uint16_t s_raw_state = 0;
static uint8_t s_debounce[NUM_BUTTONS] = {0};
static uint16_t s_repeat[NUM_BUTTONS] = {0};
static uint8_t s_started = 0;
static tap_hold_t s_menu;      /* MENU: tap on release, hold at 0.8 s (#146) */

/* ═══════════════════════════════════════════════════════════════════
 * GPIO helpers — reconfigure pins each scan phase
 * ═══════════════════════════════════════════════════════════════════ */

static void pin_input_pullup(gpio_type *port, uint16_t pin) {
    gpio_init_type cfg;
    gpio_default_para_init(&cfg);
    cfg.gpio_pins = pin;
    cfg.gpio_mode = GPIO_MODE_INPUT;
    cfg.gpio_pull = GPIO_PULL_UP;
    gpio_init(port, &cfg);
}

static void pin_input_pulldown(gpio_type *port, uint16_t pin) {
    gpio_init_type cfg;
    gpio_default_para_init(&cfg);
    cfg.gpio_pins = pin;
    cfg.gpio_mode = GPIO_MODE_INPUT;
    cfg.gpio_pull = GPIO_PULL_DOWN;
    gpio_init(port, &cfg);
}

static void pin_output_pp(gpio_type *port, uint16_t pin) {
    gpio_init_type cfg;
    gpio_default_para_init(&cfg);
    cfg.gpio_pins = pin;
    cfg.gpio_mode = GPIO_MODE_OUTPUT;
    cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_MODERATE;
    gpio_init(port, &cfg);
}

/* ═══════════════════════════════════════════════════════════════════
 * Matrix scan — called from TMR3 ISR
 * ═══════════════════════════════════════════════════════════════════ */

static uint16_t matrix_scan(void) {
#ifdef EMULATOR_BUILD
    /* Renode models no pull-ups: every undriven input reads 0, which is
     * "pressed" for POWER and UP (active low) and for the whole matrix. The
     * emulator presses keys through g_emu_key (main.c) instead, so the
     * physical scan reports nothing. Without this the scope came up under a
     * phantom "Hold to power off" countdown (EXP-85). */
    return 0;
#endif
    uint16_t events = 0;
    uint8_t row = 0;

    /* ── Passive reads ──────────────────────────────────────── */
    if (!(GPIOC->idt & (1 << 8)))   events |= 0x0001;  /* PC8: POWER */
    if (GPIOB->idt & (1 << 7))      events |= 0x0040;  /* PB7: PRM (active HIGH) */
    if (!(GPIOC->idt & (1 << 13)))  events |= 0x0400;  /* PC13: UP */

    /* ── Phase 1: Cols = output LOW, Rows = input pull-up ──── */
    pin_input_pullup(GPIOA, GPIO_PINS_7);
    pin_input_pullup(GPIOB, GPIO_PINS_0);
    pin_input_pullup(GPIOC, GPIO_PINS_5);
    pin_input_pullup(GPIOE, GPIO_PINS_2);

    pin_output_pp(GPIOA, GPIO_PINS_8);
    pin_output_pp(GPIOC, GPIO_PINS_10);
    pin_output_pp(GPIOE, GPIO_PINS_3);

    GPIOA->clr = (1 << 8);
    GPIOC->clr = (1 << 10);
    GPIOE->clr = (1 << 3);

    __NOP(); __NOP(); __NOP(); __NOP();

    if (!(GPIOA->idt & (1 << 7)))  row |= 1;
    if (!(GPIOC->idt & (1 << 5)))  row |= 2;
    if (!(GPIOB->idt & (1 << 0)))  row |= 4;
    if (!(GPIOE->idt & (1 << 2)))  row |= 8;

    /* Must be exactly one row active */
    if (row != 1 && row != 2 && row != 4 && row != 8)
        return events;

    /* ── Phase 2: Swap — Rows = output LOW, Cols = input pull-up */
    pin_input_pullup(GPIOA, GPIO_PINS_8);
    pin_input_pullup(GPIOC, GPIO_PINS_10);
    pin_input_pullup(GPIOE, GPIO_PINS_3);

    pin_output_pp(GPIOA, GPIO_PINS_7);
    pin_output_pp(GPIOB, GPIO_PINS_0);
    pin_output_pp(GPIOC, GPIO_PINS_5);
    pin_output_pp(GPIOE, GPIO_PINS_2);

    GPIOA->clr = (1 << 7);
    GPIOB->clr = (1 << 0);
    GPIOC->clr = (1 << 5);
    GPIOE->clr = (1 << 2);

    __NOP(); __NOP(); __NOP(); __NOP();

    /* Read columns, combine with row */
    if (!(GPIOE->idt & (1 << 3))) {      /* PE3 = col 1 */
        switch (row) {
            case 1: events |= 0x0080; break;  /* CH2 */
            case 2: events |= 0x0800; break;  /* DOWN */
            case 4: events |= 0x0100; break;  /* SAVE */
            case 8: events |= 0x0200; break;  /* MENU */
        }
    }
    if (!(GPIOA->idt & (1 << 8))) {      /* PA8 = col 2 */
        switch (row) {
            case 1: events |= 0x0020; break;  /* TRIGGER */
            case 2: events |= 0x0010; break;  /* SELECT */
            case 4: events |= 0x0008; break;  /* MOVE */
            case 8: events |= 0x2000; break;  /* RIGHT */
        }
    }
    if (!(GPIOC->idt & (1 << 10))) {     /* PC10 = col 3 */
        switch (row) {
            case 1: events |= 0x1000; break;  /* LEFT */
            case 2: events |= 0x0004; break;  /* CH1 */
            case 4: events |= 0x4000; break;  /* OK/PLAY */
            case 8: events |= 0x0002; break;  /* AUTO */
        }
    }

    return events;
}

/* ═══════════════════════════════════════════════════════════════════
 * TMR3 ISR — 500Hz scan + debounce
 * ═══════════════════════════════════════════════════════════════════ */

void TMR3_GLOBAL_IRQHandler(void) {
    if (!(TMR3->ists & 0x01)) return;
    TMR3->ists &= ~0x01;

    if (!s_started || s_button_queue == NULL) {
        return;
    }

    uint16_t events = matrix_scan();
    s_raw_state = events;

    /* Debounce + auto-repeat for directional buttons.
     *
     * Initial press fires at tick DEBOUNCE_CONFIRM (140ms).
     * For UP/DOWN/LEFT/RIGHT only: after REPEAT_INITIAL more ticks (500ms),
     * repeats fire every REPEAT_INTERVAL ticks (150ms, ~6.7/sec).
     *
     * POWER long-press is NOT handled here — the input task polls GPIO
     * directly for the 3-2-1 countdown (see input_handler.c BTN_POWER).
     *
     * MENU is the one key with two meanings: BTN_MENU on release after a
     * tap, BTN_MENU_HOLD at 0.8 s while still down (tap_hold.h). */
    BaseType_t any_woken = pdFALSE;

    for (int i = 0; i < NUM_BUTTONS; i++) {
        uint16_t mask = (1 << i);
        if (i == MENU_BIT) {
            tap_hold_event_t e = tap_hold_step(&s_menu, (events & mask) != 0);
            if (e != TAP_HOLD_NONE) {
                button_id_t btn = (e == TAP_HOLD_HELD) ? BTN_MENU_HOLD : BTN_MENU;
                xQueueSendFromISR(s_button_queue, &btn, &any_woken);
            }
            continue;
        }
        if (events & mask) {
            if (s_debounce[i] < 0xFF) s_debounce[i]++;
            if (s_debounce[i] == DEBOUNCE_CONFIRM) {
                /* Confirmed press — send to queue from ISR */
                button_id_t btn = bit_to_button[i];
                xQueueSendFromISR(s_button_queue, &btn, &any_woken);
                s_repeat[i] = 0;
            } else if (s_debounce[i] > DEBOUNCE_CONFIRM && (repeat_mask & mask)) {
                /* Auto-repeat for directional buttons */
                if (s_repeat[i] < 0xFFFE) s_repeat[i]++;
                if (s_repeat[i] == REPEAT_INITIAL ||
                    (s_repeat[i] > REPEAT_INITIAL &&
                     (s_repeat[i] - REPEAT_INITIAL) % REPEAT_INTERVAL == 0)) {
                    button_id_t btn = bit_to_button[i];
                    xQueueSendFromISR(s_button_queue, &btn, &any_woken);
                }
            }
        } else {
            s_debounce[i] = 0;
            s_repeat[i] = 0;
        }
    }

    portYIELD_FROM_ISR(any_woken);
}

/* ═══════════════════════════════════════════════════════════════════
 * Public API
 * ═══════════════════════════════════════════════════════════════════ */

void button_scan_init(QueueHandle_t button_queue) {
    s_button_queue = button_queue;

    /* Ensure all GPIO clocks are enabled (A, B, C, E used by matrix) */
    crm_periph_clock_enable(CRM_GPIOA_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOB_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOC_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOE_PERIPH_CLOCK, TRUE);

    /* Configure passive button pins as inputs.
     *
     * PB7 (PRM) is active-HIGH, unlike PC8/PC13 which are active-LOW. It
     * needs a PULL-DOWN so the idle state reads 0 and a press reads 1.
     * Previously this was configured pull-up (copied from fulltest2.c),
     * which made PB7 always read HIGH → press was undetectable. Working
     * config confirmed against btntest2.c @ line 176 (2026-04-01 bench test).
     */
    pin_input_pullup  (GPIOC, GPIO_PINS_8);   /* PC8: POWER (active LOW) */
    pin_input_pulldown(GPIOB, GPIO_PINS_7);   /* PB7: PRM   (active HIGH) */
    pin_input_pullup  (GPIOC, GPIO_PINS_13);  /* PC13: UP   (active LOW) */

    /* Configure TMR3: 500Hz (PSC=11999, ARR=19, APB1=120MHz) */
    crm_periph_clock_enable(CRM_TMR3_PERIPH_CLOCK, TRUE);

    TMR3->ctrl1 = 0;
    TMR3->div   = 11999;
    TMR3->pr    = 19;
    TMR3->cval  = 0;
    TMR3->ists  = 0;
    TMR3->iden  = 0;

    nvic_irq_enable(TMR3_GLOBAL_IRQn, 5, 0);
}

/* Queue a press exactly as the matrix ISR would after debounce, for the
 * remote protocol (issue #10). Never blocks: a full queue is reported, not
 * waited on, so the caller can NAK instead of claiming the press happened.
 * POWER here is a short press only; the long-press power-off countdown is
 * polled from the GPIO by the input task and cannot be triggered remotely. */
bool button_scan_inject(uint8_t id) {
    button_id_t btn = (button_id_t)id;
    if (s_button_queue == NULL) {
        return false;
    }
    return xQueueSend(s_button_queue, &btn, 0) == pdTRUE;
}

void button_scan_start(void) {
    s_started = 1;
    TMR3->ists = 0;
    TMR3->iden = (1 << 0);   /* Update interrupt enable */
    TMR3->ctrl1 |= (1 << 0);  /* Counter enable */
}

uint16_t button_scan_get_raw(void) {
    return s_raw_state;
}
