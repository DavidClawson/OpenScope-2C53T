/* The web simulator's entry points.
 *
 * main_ui.c is firmware/src/main.c up to (not including) main(), cut by the
 * Makefile. Including it here gives access to its static tasks and queues,
 * so the real display task and the real input task are what run. sim_boot()
 * does the parts of main() that are not hardware, in the same order. */
#include "main_ui.c"
#include "meter_autoselect.h"
#include "sim.h"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#define EXPORT EMSCRIPTEN_KEEPALIVE
#else
#define EXPORT
#endif

static bool off;
static void __attribute__((noreturn)) halt(void)
{
    off = true;
    for (;;) vTaskDelay(1000);
}
void power_off(void)          { halt(); }
void dfu_request_reboot(void) { halt(); }
void NVIC_SystemReset(void)   { halt(); }

uint16_t button_scan_get_raw(void) { return 0; }
void     button_scan_start(void)   {}

EXPORT void sim_boot(void)
{
    scope_state_init(scope_state_get());
    scope_cal_set_probe_source(probe_factor_from_state);
    theme_init(THEME_DARK_BLUE);
    draw_splash();
    siggen_config_t sg = { .waveform = SIGGEN_SINE, .frequency_hz = 1000.0f,
                           .amplitude_vpp = 3.3f, .offset_v = 0.0f, .duty_cycle_pct = 50 };
    siggen_init(&sg);
    meter_data_init();
    meter_voltage_wave_init();
    current_mode = MODE_OSCILLOSCOPE;       /* the release image's default */
    startup_mode = STARTUP_SCOPE;
    sim_hw_init();
    xDisplayQueue = xQueueCreate(20, sizeof(uint8_t));
    xInputQueue   = xQueueCreate(15, sizeof(button_id_t));
    xTaskCreate(vDisplayTask, "display", 768, NULL, 1, &xDisplayTaskHandle);
    xTaskCreate(vInputTask,   "key",     384, NULL, 4, &xInputTaskHandle);
    health_slot_display = health_register("display", xDisplayTaskHandle);
    health_slot_input   = health_register("key",     xInputTaskHandle);
    meter_autoselect_create_task();
    xTimerStart(xTimerCreate("1sec", 1000, pdTRUE, NULL, vOneSecondTimerCallback), 0);
}

/* Run `ms` milliseconds of instrument time. */
EXPORT void sim_step(int ms)
{
    while (ms-- > 0 && !off) {
        sim_hw_tick();
        sim_rtos_tick();
    }
}

/* A key press (button_id_t), as the key scan would post it: BTN_MENU_HOLD
 * for MENU held, BTN_MENU for a tap (tap_hold.h). */
EXPORT int sim_key(int id)
{
    if (off || id <= BTN_NONE || id > BTN_MENU_HOLD) return 0;
    return input_inject_button((button_id_t)id);
}
/* POWER is also read as a level while its countdown runs. */
EXPORT void sim_power_held(int held)
{
    if (held) GPIOC->idt &= ~(1u << 8);
    else      GPIOC->idt |=  (1u << 8);
}
EXPORT int  sim_is_off(void)        { return off; }
EXPORT void sim_signal(int preset)  { sim_hw_set_signal(preset); }

/* Translations (sim_text.c). Strings come and go through one buffer: the first
 * at 0, the second at 512, both NUL-terminated. */
static char text_buf[1024];
EXPORT char *sim_text_buf(void)         { return text_buf; }
EXPORT void  sim_lang_clear(int page)   { sim_text_clear(page); }
EXPORT void  sim_lang_add(void)         { sim_text_add(text_buf, text_buf + 512); }
EXPORT int   sim_lang_width(int font)   { return sim_text_width(text_buf, font); }
/* Where the English text in the buffer is on the screen: x | y << 9 | w << 17, or -1. */
EXPORT int   sim_lang_find(void)        { return sim_text_find(text_buf); }
EXPORT void  sim_redraw(void)
{
    const uint8_t cmd = DCMD_REDRAW_ALL;
    xQueueSend(xDisplayQueue, &cmd, 0);
}

static uint8_t rgba[LCD_HEIGHT * LCD_WIDTH * 4];
EXPORT const uint8_t *sim_frame(void)   /* 320x240 RGBA */
{
    uint8_t *p = rgba;
    for (int i = 0; i < LCD_HEIGHT * LCD_WIDTH; i++, p += 4) {
        const uint16_t c = sim_panel[i / LCD_WIDTH][i % LCD_WIDTH];
        const uint8_t r = c >> 11, g = (c >> 5) & 63, b = c & 31;
        p[0] = (uint8_t)(r << 3 | r >> 2);
        p[1] = (uint8_t)(g << 2 | g >> 4);
        p[2] = (uint8_t)(b << 3 | b >> 2);
        p[3] = 255;
    }
    return rgba;
}
