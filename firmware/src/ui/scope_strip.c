/*
 * Scope measurement strip -- see scope_strip.h.
 */
#include "scope_strip.h"
#include "lcd.h"
#include "font.h"
#include "../dsp/trig_level.h"
#include <stdio.h>
#include <string.h>

/* One byte of static RAM. Not persisted yet (the settings layout is pinned
 * by test_config_persist); the strip starts on Basic after a power cycle. */
static uint8_t g_preset = SCOPE_STRIP_BASIC;

uint8_t scope_strip_preset_get(void) { return g_preset; }
void scope_strip_preset_set(uint8_t p) { g_preset = (p < SCOPE_STRIP_PRESET_COUNT) ? p : 0u; }
uint8_t scope_strip_preset_cycle(void)
{
    g_preset = (uint8_t)((g_preset + 1u) % SCOPE_STRIP_PRESET_COUNT);
    return g_preset;
}

const char *scope_strip_preset_name(uint8_t p)
{
    static const char *const names[SCOPE_STRIP_PRESET_COUNT] = { "Basic", "Levels", "Timing" };
    return (p < SCOPE_STRIP_PRESET_COUNT) ? names[p] : "?";
}

/* ── formatters (moved from scope_ui.c's badges, 2026-12-16) ─────────── */

/* Three significant figures, mV below 1 V. Rounded once, in the unit shown,
 * so 0.9995 V reads "1.00V" and not "1000mV". */
void scope_fmt_volts(char *b, unsigned n, float v)
{
    if (v < 0.0f) v = 0.0f;
    if (v < 0.9995f) {
        snprintf(b, n, "%umV", (unsigned)(v * 1000.0f + 0.5f));
    } else if (v < 9.995f) {
        unsigned c = (unsigned)(v * 100.0f + 0.5f);
        snprintf(b, n, "%u.%02uV", c / 100u, c % 100u);
    } else if (v < 99.95f) {
        unsigned d = (unsigned)(v * 10.0f + 0.5f);
        snprintf(b, n, "%u.%uV", d / 10u, d % 10u);
    } else {
        snprintf(b, n, "%uV", (unsigned)(v + 0.5f));
    }
}

void scope_fmt_volts_signed(char *b, unsigned n, float v)
{
    char m[12];
    scope_fmt_volts(m, sizeof m, v < 0.0f ? -v : v);
    snprintf(b, n, "%s%s", (v < 0.0f && strcmp(m, "0mV") != 0) ? "-" : "", m);
}

void scope_fmt_trig_level(char *b, unsigned n, const char *prefix,
                          int32_t q4, float v_per_count)
{
    if (prefix == NULL) prefix = "";
    if (v_per_count > 0.0f) {
        char v[14];
        const int32_t d = q4 - (int32_t)TRIG_LEVEL_ZERO_CODE * 16;
        scope_fmt_volts_signed(v, sizeof v, (float)d / 16.0f * v_per_count);
        snprintf(b, n, "%s%s", prefix, v);
        return;
    }
    const unsigned q = (unsigned)(q4 < 0 ? 0 : q4);
    if (q & 15u) snprintf(b, n, "%s%u.%02u", prefix, q >> 4, (q & 15u) * 100u / 16u);
    else         snprintf(b, n, "%s%s%u", prefix, *prefix ? "" : "code ", q >> 4);
}

void scope_fmt_hz(char *b, unsigned n, float hz)
{
    if (hz < 0.0f) hz = 0.0f;
    if (hz < 999.95f) {
        const unsigned t = (unsigned)(hz * 10.0f + 0.5f);
        snprintf(b, n, "%u.%uHz", t / 10u, t % 10u);
    } else if (hz < 9995.0f) {
        const unsigned c = (unsigned)(hz / 10.0f + 0.5f);
        snprintf(b, n, "%u.%02ukHz", c / 100u, c % 100u);
    } else if (hz < 99950.0f) {
        const unsigned d = (unsigned)(hz / 100.0f + 0.5f);
        snprintf(b, n, "%u.%ukHz", d / 10u, d % 10u);
    } else if (hz < 999500.0f) {
        /* "100.0kHz" does not fit a 77 px cell beside its label. */
        snprintf(b, n, "%ukHz", (unsigned)(hz / 1000.0f + 0.5f));
    } else if (hz < 9.995e6f) {
        const unsigned c = (unsigned)(hz / 10000.0f + 0.5f);
        snprintf(b, n, "%u.%02uMHz", c / 100u, c % 100u);
    } else if (hz < 99.95e6f) {
        const unsigned d = (unsigned)(hz / 100000.0f + 0.5f);
        snprintf(b, n, "%u.%uMHz", d / 10u, d % 10u);
    } else {
        snprintf(b, n, "%uMHz", (unsigned)(hz / 1e6f + 0.5f));
    }
}

void scope_fmt_seconds(char *b, unsigned n, float s)
{
    if (s < 0.0f) s = 0.0f;
    /* Each unit ends where its rounded value would reach the next one
     * (999.5 us -> "1.00ms", never "1000us"; bench 2026-12-16), as in
     * scope_fmt_hz. */
    if (s < 0.9995e-6f) {
        snprintf(b, n, "%uns", (unsigned)(s * 1e9f + 0.5f));
    } else if (s < 9.995e-6f) {
        const unsigned c = (unsigned)(s * 1e8f + 0.5f);
        snprintf(b, n, "%u.%02uus", c / 100u, c % 100u);
    } else if (s < 99.95e-6f) {
        const unsigned d = (unsigned)(s * 1e7f + 0.5f);
        snprintf(b, n, "%u.%uus", d / 10u, d % 10u);
    } else if (s < 999.5e-6f) {
        snprintf(b, n, "%uus", (unsigned)(s * 1e6f + 0.5f));
    } else if (s < 9.995e-3f) {
        const unsigned c = (unsigned)(s * 1e5f + 0.5f);
        snprintf(b, n, "%u.%02ums", c / 100u, c % 100u);
    } else if (s < 99.95e-3f) {
        const unsigned d = (unsigned)(s * 1e4f + 0.5f);
        snprintf(b, n, "%u.%ums", d / 10u, d % 10u);
    } else if (s < 0.9995f) {
        snprintf(b, n, "%ums", (unsigned)(s * 1e3f + 0.5f));
    } else if (s < 99.995f) {
        const unsigned c = (unsigned)(s * 100.0f + 0.5f);
        snprintf(b, n, "%u.%02us", c / 100u, c % 100u);
    } else {
        snprintf(b, n, "%us", (unsigned)(s + 0.5f));
    }
}

/* ── one cell per quantity ──────────────────────────────────────────── */

static void na(scope_strip_cell_t *c, const char *label)
{
    c->label = label;
    snprintf(c->value, sizeof c->value, "--");
    c->tone = SCOPE_STRIP_TONE_NA;
}

static void val(scope_strip_cell_t *c, const char *label)
{
    c->label = label;
    c->tone = SCOPE_STRIP_TONE_VALUE;
}

/* An amplitude in counts: volts where the range is calibrated, honest ADC
 * counts where it is not, "clip" where the record touches a rail (its
 * extremes are the rail's, scope_measure.h). */
static void amplitude(scope_strip_cell_t *c, const char *label,
                      const scope_strip_input_t *in, float counts)
{
    if (!in->have) { na(c, label); return; }
    if (in->m.clipped) {
        c->label = label;
        snprintf(c->value, sizeof c->value, "clip");
        c->tone = SCOPE_STRIP_TONE_CLIP;
        return;
    }
    val(c, label);
    if (counts < 0.0f) counts = 0.0f;
    if (in->k > 0.0f) scope_fmt_volts(c->value, sizeof c->value, counts * in->k);
    else              snprintf(c->value, sizeof c->value, "%ucnt", (unsigned)(counts + 0.5f));
}

/* Spectral, held by the caller; "--" when it declined (scope_freq.h), and
 * "fs low" when it declined because the record has too few samples per
 * period to tell a fundamental from a fold (#120): the one refusal the user
 * can fix, with a faster timebase. */
static void freq(scope_strip_cell_t *c, const scope_strip_input_t *in)
{
    if (in->have && in->hz <= 0.0f && in->fs_low) {
        c->label = "Freq";
        snprintf(c->value, sizeof c->value, "fs low");
        c->tone = SCOPE_STRIP_TONE_FS_LOW;
        return;
    }
    if (!in->have || in->hz <= 0.0f) { na(c, "Freq"); return; }
    val(c, "Freq");
    scope_fmt_hz(c->value, sizeof c->value, in->hz);
}

/* Seconds as 1/Freq while the spectral estimate stands; otherwise the
 * crossing period in SAMPLES, never converted: it is 5-50% out (EXP-13). */
static void period(scope_strip_cell_t *c, const scope_strip_input_t *in)
{
    if (in->have && in->hz > 0.0f) {
        val(c, "Per");
        scope_fmt_seconds(c->value, sizeof c->value, 1.0f / in->hz);
    } else if (in->have && in->m.period_valid && !in->fs_low) {
        /* Not under "fs low": the crossings are the fold's (#120). */
        val(c, "Per");
        snprintf(c->value, sizeof c->value, "%usmp", (unsigned)(in->m.period_samples + 0.5f));
    } else {
        na(c, "Per");
    }
}

static void duty(scope_strip_cell_t *c, const scope_strip_input_t *in)
{
    /* A flat record's mid-level sits in the noise: duty would measure dither.
     * Under "fs low" the record is a fold, and so is its duty: a 50% square
     * at 1,250 S/s read 60.1% (#120 bench, 2026-12-16). */
    if (!in->have || !in->m.level_valid || (in->fs_low && in->hz <= 0.0f)) {
        na(c, "Duty");
        return;
    }
    val(c, "Duty");
    float d = in->m.duty_pct;
    if (d < 0.0f) d = 0.0f;
    const unsigned t = (unsigned)(d * 10.0f + 0.5f);
    /* "100%", not "100.0%": no value wider than "99.9%", so a translated
     * label of up to 37 px still fits beside it (Russian "Duty" is 36, #160). */
    if (t >= 1000u) snprintf(c->value, sizeof c->value, "%u%%", t / 10u);
    else            snprintf(c->value, sizeof c->value, "%u.%u%%", t / 10u, t % 10u);
}

/* 10-90% edge time. Samples times the sample interval where the code's rate
 * is measured; a sub-sample edge is shown as "<" one sample, since the
 * record cannot resolve it (a square's edge at these rates is one sample). */
static void edge(scope_strip_cell_t *c, const char *label, bool ok, float smp,
                 const scope_strip_input_t *in)
{
    if (!in->have || !ok) { na(c, label); return; }
    val(c, label);
    if (in->fs > 0.0f) {
        if (smp < 1.0f) {
            char t[SCOPE_STRIP_TXT - 1];
            scope_fmt_seconds(t, sizeof t, 1.0f / in->fs);
            snprintf(c->value, sizeof c->value, "<%s", t);
        } else {
            scope_fmt_seconds(c->value, sizeof c->value, smp / in->fs);
        }
    } else {
        snprintf(c->value, sizeof c->value, smp < 1.0f ? "<1smp" : "%usmp",
                 (unsigned)(smp + 0.5f));
    }
}

void scope_strip_cells(uint8_t preset, const scope_strip_input_t *in,
                       scope_strip_cell_t out[SCOPE_STRIP_CELLS])
{
    memset(out, 0, sizeof(scope_strip_cell_t) * SCOPE_STRIP_CELLS);
    if (in->peak) {
        static const char *const lbl[SCOPE_STRIP_PRESET_COUNT][SCOPE_STRIP_CELLS] = {
            [SCOPE_STRIP_BASIC]  = { "Freq", "Vpp", "Vrms", "Duty" },
            [SCOPE_STRIP_LEVELS] = { "+Pk", "-Pk", "Vpp", "Vrms" },
            [SCOPE_STRIP_TIMING] = { "Freq", "Per", "Rise", "Fall" },
        };
        if (preset >= SCOPE_STRIP_PRESET_COUNT) preset = SCOPE_STRIP_BASIC;
        for (int i = 0; i < SCOPE_STRIP_CELLS; i++) {
            if (strcmp(lbl[preset][i], "Vpp") == 0)
                amplitude(&out[i], "Vpp", in, (float)in->m.pp);
            else
                na(&out[i], lbl[preset][i]);
        }
        return;
    }
    const float lo  = in->m.fine ? in->m.lo_fine : (float)in->m.lo_robust;
    const float hi  = in->m.fine ? in->m.hi_fine : (float)in->m.hi_robust;
    const float pp  = in->m.fine ? hi - lo : (float)in->m.pp_robust;
    const float rms = in->m.ac_rms;
    switch (preset) {
    case SCOPE_STRIP_LEVELS:
        amplitude(&out[0], "+Pk", in, hi - in->m.mean);
        amplitude(&out[1], "-Pk", in, in->m.mean - lo);
        amplitude(&out[2], "Vpp", in, pp);
        amplitude(&out[3], "Vrms", in, rms);
        break;
    case SCOPE_STRIP_TIMING:
        freq(&out[0], in);
        period(&out[1], in);
        edge(&out[2], "Rise", in->m.rise_valid, in->m.rise_samples, in);
        edge(&out[3], "Fall", in->m.fall_valid, in->m.fall_samples, in);
        break;
    case SCOPE_STRIP_BASIC:
    default:
        freq(&out[0], in);
        amplitude(&out[1], "Vpp", in, pp);
        amplitude(&out[2], "Vrms", in, rms);
        duty(&out[3], in);
        break;
    }
}

/* ── drawing ────────────────────────────────────────────────────────── */

#define CELL_PAD_L  1       /* label from the cell's left edge (a 1 px column of background still separates cells) */
#define CELL_PAD_R  3       /* value from the next cell */
#define CELL_GAP    3       /* at least this between label and value */

bool scope_strip_cell_fits(const scope_strip_cell_t *c)
{
    const int lw = c->label ? (int)font_string_width(c->label, &font_small) : 0;
    const int vw = (int)font_string_width(c->value, &font_small);
    return CELL_PAD_L + lw + CELL_GAP + vw + CELL_PAD_R <= SCOPE_STRIP_CELL_W;
}

void scope_strip_draw_row(uint8_t ch, const scope_strip_input_t *in,
                          uint8_t cells, const theme_t *th)
{
    const uint16_t y  = (uint16_t)(SCOPE_STRIP_Y + ch * SCOPE_STRIP_ROW_H);
    const uint16_t cc = ch ? th->ch2 : th->ch1;
    const uint16_t bg = th->background;
    const char num[2] = { (char)('1' + ch), '\0' };

    /* Badge: a dark digit on the channel's colour (grey when off), the same
     * mark the top bar uses. */
    font_draw_string_box(0, y, SCOPE_STRIP_BADGE_W, num, bg,
                         in->enabled ? cc : th->text_secondary,
                         &font_small, FONT_ALIGN_CENTER);
    lcd_fill_rect(SCOPE_STRIP_BADGE_W, y, 2, SCOPE_STRIP_ROW_H, bg);

    if (cells > SCOPE_STRIP_CELLS) cells = SCOPE_STRIP_CELLS;
    const uint16_t w_all = (uint16_t)(cells * SCOPE_STRIP_CELL_W);

    if (!in->enabled) {
        font_draw_string_box(SCOPE_STRIP_CELL_X0, y, w_all, "off",
                             th->text_secondary, bg, &font_small, FONT_ALIGN_LEFT);
        return;
    }

    scope_strip_cell_t c[SCOPE_STRIP_CELLS];
    scope_strip_cells(g_preset, in, c);
    for (uint8_t i = 0; i < cells; i++) {
        const uint16_t x = (uint16_t)(SCOPE_STRIP_CELL_X0 + i * SCOPE_STRIP_CELL_W);
        const uint16_t vc = (c[i].tone == SCOPE_STRIP_TONE_CLIP ||
                             c[i].tone == SCOPE_STRIP_TONE_FS_LOW) ? th->warning
                          : (c[i].tone == SCOPE_STRIP_TONE_NA)   ? th->text_secondary : cc;
        const uint16_t lw = (uint16_t)font_string_width(c[i].label, &font_small);
        /* Opaque boxes edge to edge, so a shorter value never leaves the tail
         * of a longer one and nothing is cleared first (no flicker). */
        font_draw_string_box(x, y, (uint16_t)(CELL_PAD_L + lw), c[i].label,
                             th->text_secondary, bg, &font_small, FONT_ALIGN_RIGHT);
        font_draw_string_box((uint16_t)(x + CELL_PAD_L + lw), y,
                             (uint16_t)(SCOPE_STRIP_CELL_W - CELL_PAD_L - lw - CELL_PAD_R),
                             c[i].value, vc, bg, &font_small, FONT_ALIGN_RIGHT);
        lcd_fill_rect((uint16_t)(x + SCOPE_STRIP_CELL_W - CELL_PAD_R), y,
                      CELL_PAD_R, SCOPE_STRIP_ROW_H, bg);
    }
}
