/*
 * OpenScope 2C53T - Signal Generator UI
 */

#include "ui.h"
#include "lcd.h"
#include "font.h"
#include "theme.h"
#include "signal_gen.h"

/* Helper: format a float as "X.X" into buf, returns length written */
static int fmt_float1(char *buf, float val)
{
    int i = 0;
    int whole = (int)val;
    int frac = (int)((val - (float)whole) * 10.0f + 0.5f);
    if (frac >= 10) { whole++; frac = 0; }
    if (whole >= 10) buf[i++] = (char)('0' + whole / 10);
    buf[i++] = (char)('0' + whole % 10);
    buf[i++] = '.';
    buf[i++] = (char)('0' + frac);
    return i;
}

/* Draw the signal generator screen: rows 16-223. The bottom bar is
 * draw_siggen_hints(). */
void draw_siggen_screen(uint32_t frame)
{
    (void)frame;
    const theme_t *th = theme_get();
    lcd_fill_rect(0, 16, LCD_WIDTH, LCD_HEIGHT - 32, th->background);

    const siggen_config_t *cfg = siggen_get_config();

    /* Waveform preview: generate samples and plot */
    static int16_t preview_buf[280];
    float preview_rate = cfg->frequency_hz * 280.0f / 2.5f;
    if (preview_rate < 1.0f) preview_rate = 1.0f;

    siggen_fill_buffer(preview_buf, 280, preview_rate);

    uint16_t y_center = 75;
    for (uint16_t x = 0; x < 280; x++) {
        int16_t y_off = (int16_t)(((int32_t)preview_buf[x] * 30) / 32767);
        uint16_t py = (uint16_t)(y_center - y_off);
        if (py >= 18 && py < LCD_HEIGHT - 16) {
            lcd_set_pixel(x + 20, py, th->ch1);
            if (py + 1 < LCD_HEIGHT - 16)
                lcd_set_pixel(x + 20, py + 1, th->ch1);
        }
    }

    /* Parameter display below waveform */
    uint16_t param_y = 112;
    uint16_t label_x = 20;
    uint16_t value_x = 120;

    /* Waveform name */
    static const char *wave_names[] = {
        "Sine", "Square", "Triangle", "Sawtooth",
        "FullRect", "HalfRect", "Pulse", "Noise"
    };
    const char *wname = (cfg->waveform < SIGGEN_WAVEFORM_COUNT)
                        ? wave_names[cfg->waveform] : "?";

    font_draw_string(label_x, param_y, "Waveform",
                     th->text_secondary, th->background, &font_small);
    font_draw_string(value_x, param_y, wname,
                     th->text_primary, th->background, &font_medium);

    /* Frequency */
    char freq_str[16];
    int i = 0;
    float f = cfg->frequency_hz;
    if (f >= 1000.0f) {
        int fk = (int)(f / 1000.0f);
        int fd = ((int)f % 1000) / 100;
        if (fk >= 10) freq_str[i++] = (char)('0' + fk / 10);
        freq_str[i++] = (char)('0' + fk % 10);
        freq_str[i++] = '.';
        freq_str[i++] = (char)('0' + fd);
        freq_str[i++] = ' ';
        freq_str[i++] = 'k'; freq_str[i++] = 'H'; freq_str[i++] = 'z';
    } else {
        int fi = (int)f;
        if (fi >= 100) freq_str[i++] = (char)('0' + fi / 100);
        if (fi >= 10) freq_str[i++] = (char)('0' + (fi / 10) % 10);
        freq_str[i++] = (char)('0' + fi % 10);
        freq_str[i++] = ' ';
        freq_str[i++] = 'H'; freq_str[i++] = 'z';
    }
    freq_str[i] = '\0';

    font_draw_string(label_x, param_y + 22, "Frequency",
                     th->text_secondary, th->background, &font_small);
    font_draw_string(value_x, param_y + 20, freq_str,
                     th->text_primary, th->background, &font_medium);

    /* Amplitude -- now dynamic */
    char amp_str[16];
    i = fmt_float1(amp_str, cfg->amplitude_vpp);
    amp_str[i++] = ' '; amp_str[i++] = 'V';
    amp_str[i++] = 'p'; amp_str[i++] = 'p';
    amp_str[i] = '\0';

    font_draw_string(label_x, param_y + 44, "Amplitude",
                     th->text_secondary, th->background, &font_small);
    font_draw_string(value_x, param_y + 42, amp_str,
                     th->text_primary, th->background, &font_medium);

    /* Duty cycle -- show for square and pulse waveforms */
    if (cfg->waveform == SIGGEN_SQUARE || cfg->waveform == SIGGEN_PULSE) {
        char duty_str[8];
        int d = cfg->duty_cycle_pct;
        i = 0;
        if (d >= 10) duty_str[i++] = (char)('0' + d / 10);
        duty_str[i++] = (char)('0' + d % 10);
        duty_str[i++] = '%';
        duty_str[i] = '\0';

        font_draw_string(label_x, param_y + 66, "Duty",
                         th->text_secondary, th->background, &font_small);
        font_draw_string(value_x, param_y + 64, duty_str,
                         th->text_primary, th->background, &font_medium);
    } else {
        /* Offset for non-duty-cycle waveforms */
        font_draw_string(label_x, param_y + 66, "Offset",
                         th->text_secondary, th->background, &font_small);
        font_draw_string(value_x, param_y + 64, "0.0 V",
                         th->text_primary, th->background, &font_medium);
    }

    /* Output state - prominent */
    if (cfg->output_enabled) {
        font_draw_string(value_x, param_y + 86, "OUTPUT ON",
                         th->success, th->background, &font_large);
    } else {
        font_draw_string(value_x, param_y + 86, "OUTPUT OFF",
                         th->warning, th->background, &font_large);
    }
    draw_gen_sign();        /* now, not at the status bar's next second */
}

/* The keys, in the bottom bar. What they set is on the panel above. */
void draw_siggen_hints(void)
{
    const theme_t *th = theme_get();
    font_draw_string(4, LCD_HEIGHT - 14,
                     "SELECT:Wave  PRM:Freq  U/D:Amp  L/R:Duty  OK:On/Off",
                     th->text_secondary, th->status_bar_bg, &font_small);
}
