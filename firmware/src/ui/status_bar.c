/*
 * OpenScope 2C53T - Status Bar and Splash Screen UI
 */

#include "scope_geom.h"
#include "scope_layout.h"
#include "ui.h"
#include "lcd.h"
#include "font.h"
#include "theme.h"
#include "scope_state.h"
#include "scope_cal.h"
#include "scope_timebase.h"
#include "scope_softkey.h"
#include "signal_gen.h"
#include "fpga.h"
#include "battery.h"
#include "power.h"
#include "at32f403a_407.h"
#include <stdio.h>

/* Track whether status bar has been drawn once (first draw needs full clear) */
static uint8_t status_bar_drawn = 0;

/* The scope's readout, in the top bar since the softkey bar took the bottom
 * edge (softkey UI P2, 2026-12-15): CH1 and CH2 volts/div + coupling, the
 * timebase, the trigger mode and edge. Four fixed boxes, each painted opaque
 * so a shorter string never leaves the tail of a longer one. The selected
 * channel (the one the arrows and its menu act on) is underlined in its own
 * colour. The channel number is a badge -- a dark digit on the channel's
 * colour -- because "1:637mV" read as a decimal number on the first image.
 *
 * Every label is DERIVED, as it was in the bottom bar: volts/div from the
 * bench-measured gain (scope_cal.h; uncalibrated ranges read "--", provisional
 * ones carry '~'), the timebase from the measured sample rate and this
 * renderer's 32 samples per division (scope_timebase.h). */
#define SB_Y      2
#define SB_CH1_X  2
#define SB_CH2_X  86
#define SB_BOX_W  82        /* badge + widest tag, "~12.52V AC" */
#define SB_BADGE_W 10
#define SB_H_X    170
#define SB_H_W    57        /* "H:64.00ms" is 56 px */
#define SB_TRIG_X 227
#define SB_TRIG_W 49        /* state ("Ready" is 33 px) + slope */
#define SB_SLOPE_W 15       /* "2v" is 14 px */
#define SB_GEN_X  277       /* a badge wide; the battery starts at 287 */

static void scope_status_draw(void)
{
    const theme_t *th = theme_get();
    const scope_state_t *ss = scope_state_get();
    const uint16_t bg = th->status_bar_bg;
    char buf[24];

#ifdef FEATURE_FFT
    if (scope_view == SCOPE_VIEW_FFT || scope_view == SCOPE_VIEW_SPLIT ||
        scope_view == SCOPE_VIEW_WATERFALL) {
        static const char *const win_names[] = { "Rect", "Hann", "Hamm", "BHar", "Flat" };
        const fft_config_t *cfg = fft_get_config();
        font_draw_string_box(SB_CH1_X, SB_Y, SB_BOX_W, "FFT 4096pt", th->ch1, bg,
                             &font_small, FONT_ALIGN_LEFT);
        snprintf(buf, sizeof(buf), "%s%s%s",
                 (cfg && cfg->window < FFT_WINDOW_COUNT) ? win_names[cfg->window] : "?",
                 (cfg && cfg->avg_count > 0) ? " AVG" : "",
                 (cfg && cfg->max_hold) ? " MH" : "");
        font_draw_string_box(SB_CH2_X, SB_Y, SB_BOX_W, buf, th->success, bg,
                             &font_small, FONT_ALIGN_LEFT);
    } else
#endif
    {
        /* What the arrows adjust when it is not V/div ("Pos", "Lvl", ...),
         * as a badge at the right of the selected channel's box: the bar
         * that says so on the Arrows key can be hidden (scope_layout.h). */
        uint8_t tag_ch = 0;
        const char *tag = scope_arrows_tag(&tag_ch);
        for (uint8_t ch = 0; ch < 2; ch++) {
            const channel_state_t *c = ch ? &ss->ch2 : &ss->ch1;
            const uint16_t x = ch ? SB_CH2_X : SB_CH1_X;
            const uint16_t col = c->enabled ? (ch ? th->ch2 : th->ch1) : th->text_secondary;
            const char num[2] = { (char)('1' + ch), '\0' };
            font_draw_string_box(x, SB_Y, SB_BADGE_W, num, th->background, col,
                                 &font_small, FONT_ALIGN_CENTER);
            lcd_fill_rect(x + SB_BADGE_W, SB_Y, 2, font_small.height, bg);
            const char *t = (tag != NULL && tag_ch == ch) ? tag : NULL;
            const uint16_t tag_w = t ? (uint16_t)(font_string_width(t, &font_small) + 4u) : 0u;
            const uint16_t text_w = (uint16_t)(SB_BOX_W - SB_BADGE_W - 2u - (t ? tag_w + 2u : 0u));
            char vd[12] = "";
            if (c->enabled) {
                scope_cal_range_label((uint8_t)(ch + 1u), c->vdiv_idx, vd, sizeof(vd));
                snprintf(buf, sizeof(buf), "%s %s", vd, coupling_labels[c->coupling]);
                if (font_string_width(buf, &font_small) > text_w)
                    snprintf(buf, sizeof(buf), "%s", vd);   /* the tag before the coupling */
            } else {
                snprintf(buf, sizeof(buf), "off");
            }
            font_draw_string_box(x + SB_BADGE_W + 2, SB_Y, text_w, buf,
                                 col, bg, &font_small, FONT_ALIGN_LEFT);
            if (t) {
                const uint16_t tx = (uint16_t)(x + SB_BOX_W - tag_w);
                lcd_fill_rect((uint16_t)(tx - 2u), SB_Y, 2, font_small.height, bg);
                font_draw_string_box(tx, SB_Y, tag_w, t, th->background, th->highlight,
                                     &font_small, FONT_ALIGN_CENTER);
            }
            /* Selection: 2 px under the tag (rows 14-15 of the 16 px bar). */
            lcd_fill_rect(x, SB_Y + font_small.height, SB_BOX_W, 2,
                          (active_channel == ch) ? col : bg);
        }
    }

    char tb[12];
    scope_timebase_label(ss->timebase_idx, tb, sizeof(tb));
    snprintf(buf, sizeof(buf), "H:%s", tb);
    font_draw_string_box(SB_H_X, SB_Y, SB_H_W, buf, th->text_primary, bg,
                         &font_small, FONT_ALIGN_LEFT);

    /* Trigger: what it is DOING (F05: this used to be fixed text per mode,
     * "Trig'd" in NORMAL with nothing connected), then the source and edge
     * in the source channel's colour. The mode itself is on the softkey bar
     * ("Trigger Auto >"). */
    {
        const char *st;
        uint16_t sc;
        if (!ss->running) {
            st = "STOP";  sc = th->warning;
        } else {
            switch (fpga_acq_trigger_state()) {
            case FPGA_TRIG_ST_TRIGD: st = "Trig'd"; sc = th->success;        break;
            case FPGA_TRIG_ST_WAIT:  st = "Wait";   sc = th->highlight;      break;
            case FPGA_TRIG_ST_ARMED: st = "Ready";  sc = th->highlight;      break;
            case FPGA_TRIG_ST_DONE:  st = "Done";   sc = th->success;        break;
            case FPGA_TRIG_ST_AUTO:
            default:                 st = "Auto";   sc = th->text_secondary; break;
            }
        }
        font_draw_string_box(SB_TRIG_X, SB_Y, SB_TRIG_W - SB_SLOPE_W, st, sc, bg,
                             &font_small, FONT_ALIGN_LEFT);
        const bool src2 = (ss->trigger.source == TRIG_SRC_CH2);
        snprintf(buf, sizeof(buf), "%c%c", src2 ? '2' : '1',
                 ss->trigger.edge == TRIG_RISING ? '^' : 'v');
        font_draw_string_box(SB_TRIG_X + SB_TRIG_W - SB_SLOPE_W, SB_Y, SB_SLOPE_W, buf,
                             src2 ? th->ch2 : th->ch1, bg, &font_small, FONT_ALIGN_RIGHT);
    }
}

/* The generator keeps playing when you leave its screen, so every screen says
 * when it is on: "GEN", as on the jack, or just "G" in the scope's full row. */
void draw_gen_sign(void)
{
    const theme_t *th = theme_get();
    const bool on = siggen_get_config()->output_enabled;
    const bool scope = (current_mode == MODE_OSCILLOSCOPE);
    font_draw_string_box(scope ? SB_GEN_X : 200, SB_Y, scope ? SB_BADGE_W : 26,
                         !on ? "" : scope ? "G" : "GEN", th->background,
                         on ? th->highlight : th->status_bar_bg,
                         &font_small, FONT_ALIGN_CENTER);
}

/* Draw the top status bar */
void draw_status_bar(void)
{
    const theme_t *th = theme_get();

    /* Full clear only on first draw or mode change */
    if (!status_bar_drawn) {
        lcd_fill_rect(0, 0, LCD_WIDTH, 16, th->status_bar_bg);
        if (current_mode == MODE_OSCILLOSCOPE) {
            scope_status_draw();            /* the scope's readout owns this row */
        } else {
            font_draw_string(4, 2, "OpenScope", th->ch2, th->status_bar_bg, &font_small);
            font_draw_string_right(LCD_WIDTH - 50, 2, "2C53T",
                                   th->text_primary, th->status_bar_bg, &font_small);
        }
        status_bar_drawn = 1;
    }

    /* Mode indicator (pad to fixed width to overwrite old text). Not in the
     * scope: its readout is unmistakably a scope, and needs the row. */
    if (current_mode != MODE_OSCILLOSCOPE) {
        const char *mode_names[] = { "SCOPE ", "METER ", "SIGGEN", "SETUP " };
        font_draw_string(120, 2, mode_names[current_mode],
                         th->success, th->status_bar_bg, &font_small);
    }

    /* Battery status */
    {
        char buf[12];
        if (battery_is_critical()) {
            /* Flash LOW warning — alternates red/dark each second */
            uint16_t color = (uptime_seconds & 1) ? th->warning : th->status_bar_bg;
            snprintf(buf, sizeof(buf), " LOW");
            font_draw_string_right(LCD_WIDTH - 4, 2, buf,
                                   color, th->status_bar_bg, &font_small);
        } else if (battery_is_charging()) {
            snprintf(buf, sizeof(buf), " CHG");
            font_draw_string_right(LCD_WIDTH - 4, 2, buf,
                                   th->success, th->status_bar_bg, &font_small);
        } else {
            uint8_t pct = battery_percent();
            snprintf(buf, sizeof(buf), "%3d%%", pct);
            uint16_t bat_color = (pct <= 15) ? th->warning :
                                 (pct <= 30) ? 0xFE00 : th->success;
            font_draw_string_right(LCD_WIDTH - 4, 2, buf,
                                   bat_color, th->status_bar_bg, &font_small);
        }
    }
    draw_gen_sign();        /* after the battery: " LOW" starts 3 px before it */

    /* Auto-shutdown at critical battery — protect the LiPo cell */
    if (battery_is_critical()) {
        static uint8_t shutdown_timer = 0;
        shutdown_timer++;
        if (shutdown_timer >= 30) {  /* 30 seconds of critical = shutdown */
            lcd_fill_rect(40, 80, 240, 80, 0x0000);
            font_draw_string_center(160, 95, "Battery Critical",
                                    th->warning, 0x0000, &font_large);
            font_draw_string_center(160, 130, "Shutting down...",
                                    th->text_secondary, 0x0000, &font_medium);
            /* Brief delay so user can see the message */
            for (volatile uint32_t d = 0; d < 100000000; d++);
            power_off();             /* PC9 LOW, then reset (power.h) */
        }
    }
}

/* Force full redraw on next status bar update (call on theme/mode change) */
void status_bar_invalidate(void)
{
    status_bar_drawn = 0;
}

/* Draw the bottom info bar */
void draw_info_bar(void)
{
    const theme_t *th = theme_get();
    /* The meter's bottom edge is its softkey bar (softkey UI P1). */
    if (current_mode == MODE_MULTIMETER) {
        meter_softkeys_draw();
        return;
    }
    /* The scope's too (P2): the readout that used to sit here is in the top
     * bar now, so both are repainted together whenever either changes. */
    if (current_mode == MODE_OSCILLOSCOPE) {
        if (scope_bars_shown())
            scope_softkeys_draw();
        else                            /* the spare rows under the tall plot */
            lcd_fill_rect(0, SCOPE_PLOT_BOT_TALL, LCD_WIDTH,
                          LCD_HEIGHT - SCOPE_PLOT_BOT_TALL, th->background);
        scope_status_draw();
        return;
    }
    lcd_fill_rect(0, LCD_HEIGHT - 16, LCD_WIDTH, 16, th->status_bar_bg);

    uint16_t ib = th->status_bar_bg;
    switch (current_mode) {
    case MODE_SIGNAL_GEN:
        draw_siggen_hints();
        break;
    case MODE_SETTINGS:
        font_draw_string(4, LCD_HEIGHT - 14, "MENU/SELECT to navigate",
                         th->text_secondary, ib, &font_small);
        break;
    default:
        break;
    }
}

/* Boot splash.
 *
 * If a generated splash_image.h exists (see scripts/generate_splash.py — any
 * PNG/JPG dropped at firmware/assets/splash.png, letterboxed to 320x240 and
 * RLE-compressed at build-prep time), draw that. Otherwise fall back to the
 * original text splash, so the build never depends on the asset pipeline. */
#if defined(__has_include)
#  if __has_include("splash_image.h")
#    include "splash_image.h"
#  endif
#endif

void draw_splash(void)
{
#ifdef SPLASH_IMAGE_H
    /* Stream the RLE image straight into one full-screen window. Records are
     * (uint8 run, uint16 LE color); runs cross row boundaries freely. */
    lcd_set_window(0, 0, SPLASH_IMAGE_WIDTH, SPLASH_IMAGE_HEIGHT);
    const uint8_t *p   = splash_image_rle;
    const uint8_t *end = splash_image_rle + sizeof(splash_image_rle);
    while (p + 3 <= end) {
        uint8_t  run   = p[0];
        uint16_t color = (uint16_t)(p[1] | ((uint16_t)p[2] << 8));
        p += 3;
        while (run--)
            lcd_write_data(color);
    }
#else
    lcd_clear(COLOR_BLACK);

    /* Title - large font, centered */
    font_draw_string_center(LCD_WIDTH / 2, 50, "OpenScope 2C53T",
                            COLOR_CYAN, COLOR_BLACK, &font_large);

    /* Version */
    font_draw_string_center(LCD_WIDTH / 2, 85, "Custom Firmware v0.1",
                            COLOR_WHITE, COLOR_BLACK, &font_medium);

    /* Hardware info */
    font_draw_string_center(LCD_WIDTH / 2, 125, "AT32F403A | FreeRTOS",
                            COLOR_GRAY, COLOR_BLACK, &font_small);
    font_draw_string_center(LCD_WIDTH / 2, 142, "ST7789V 320x240",
                            COLOR_GRAY, COLOR_BLACK, &font_small);

    /* Repo */
    font_draw_string_center(LCD_WIDTH / 2, 190, "github.com/",
                            COLOR_DARK_GRAY, COLOR_BLACK, &font_small);
    font_draw_string_center(LCD_WIDTH / 2, 206, "DavidClawson/OpenScope-2C53T",
                            COLOR_DARK_GRAY, COLOR_BLACK, &font_small);
#endif
}
