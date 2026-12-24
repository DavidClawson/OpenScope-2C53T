/*
 * Alternator ripple screen (Settings > Alternator Ripple). SKETCH: never run
 * on hardware (docs/specs/modules/alternator-ripple.md).
 *
 * Borrows the scope: CH1, AC coupled, 25 kS/s, on the most sensitive range the
 * ripple fits. AC coupling, because on a range that shows 14 V one ADC count
 * is about as large as a healthy alternator's whole ripple. So it says nothing
 * about the charging voltage; that is the meter's job.
 *
 * Everything runs in the display task. Leaving by any route gives the scope
 * back, because the service call compares what is on the screen with what is
 * borrowed instead of relying on a key handler to clean up.
 */
#include "alternator_test.h"
#include "adc_rail.h"
#include "font.h"
#include "fpga.h"
#include "lcd.h"
#include "scope_cal.h"
#include "scope_loan.h"
#include "scope_state.h"
#include "scope_timebase.h"
#include "theme.h"
#include "trig_level.h"
#include "ui.h"
#include "FreeRTOS.h"
#include "task.h"
#include <stdio.h>
#include <string.h>

#define CH          1u
#define TIMEBASE    0x0Fu           /* 25 kS/s, 41 ms: ripple up to 12 kHz */
#define RANGE_FIRST 4u
#define RANGE_MAX   7u
#define VPC_MIN     0.0018f         /* no finer than this per count, at the tip */
#define SETTLE_MS   800u            /* relay + the AC coupling's 9 Hz corner */
#define N           (FPGA_ADC_BUF_SIZE - 1u)    /* sample 0 is skipped */

#define PLOT_Y      142
#define PLOT_H      62

static int16_t       rec[N];
static uint32_t      rec_gen;
static alt_ripple_t  res;
static alt_verdict_t verdict, pending;
static bool          lent, return_due, have, hold, set_ok, railed, ordered;
static uint32_t      ready_at;

static uint8_t range_now(void) { return scope_state_get()->ch1.vdiv_idx; }

static void restart(void)
{
    have = false;
    pending = (alt_verdict_t)-1;
    ready_at = xTaskGetTickCount() + SETTLE_MS;
}

/* A whole record, not one the acquisition was writing. */
static bool snapshot(void)
{
    const uint32_t g = fpga_acq_frame_generation();
    if ((g & 1u) || g == rec_gen || !fpga_data_ready()) return false;
    const volatile uint8_t *b = fpga_get_ch1_buf();
    for (uint32_t i = 0; i < N; i++) rec[i] = b[i + 1u];
    const bool in_order = fpga_acq_record_time_ordered();
    if (fpga_acq_frame_generation() != g) return false;
    rec_gen = g;
    ordered = in_order;
    if (ordered) return true;
    /* Untriggered, so there is a join somewhere in it that would read as an
     * uneven pulse. Use it only to aim the trigger at the middle. */
    int32_t sum = 0;
    for (uint32_t i = 0; i < N; i++) sum += rec[i];
    const int32_t q4 = (sum * 16) / (int32_t)N - FPGA_ADC_OFFSET * 16;
    const trigger_state_t *t = &scope_state_get()->trigger;
    const int32_t off = q4 - trig_level_q4(t->level, t->fine);
    if (off > 32 || off < -32) (void)scope_loan_level(q4);
    return true;
}

/* One step to a range that fits better; true if it moved. */
static bool rerange(void)
{
    uint32_t rails = 0;
    int16_t lo = 255, hi = 0;
    for (uint32_t i = 0; i < N; i++) {
        rails += adc_on_rail((uint8_t)rec[i]);
        if (rec[i] < lo) lo = rec[i];
        if (rec[i] > hi) hi = rec[i];
    }
    const uint8_t r = range_now();
    uint8_t to = r;
    railed = rails > N / 100u;
    if (railed && r < RANGE_MAX) to++;
    else if (!railed && hi - lo < 60 && r > 0 &&
             scope_cal_volts_per_count(CH, (uint8_t)(r - 1u)) >= VPC_MIN) to--;
    if (to == r || !scope_loan_range(CH, to)) return false;
    return true;
}

static bool measure(void)
{
    if (hold || (int32_t)(xTaskGetTickCount() - ready_at) < 0) return false;
    if (!snapshot()) return false;
    if (rerange()) { restart(); return true; }
    alt_ripple_t r;
    alternator_ripple(rec, N, scope_timebase_sample_rate(TIMEBASE),
                      scope_cal_volts_per_count(CH, range_now()), &r);
    /* An untriggered record can say how big the ripple is, not its shape. */
    if (!ordered && r.shape != ALT_SHAPE_UNKNOWN) return false;
    const alt_verdict_t v = alternator_verdict(&r);
    res = r;
    if (v == pending || !have) verdict = v;     /* a change must be seen twice */
    pending = v;
    have = true;
    return true;
}

bool alternator_ui_service(void)
{
    const bool open = current_mode == MODE_SETTINGS && settings_depth == 7;
    if (open && !lent) {
        const scope_loan_t want = { CH, RANGE_FIRST, COUPLING_AC, TIMEBASE };
        hold = railed = false;
        lent = true;
        set_ok = scope_lend(&want);
        restart();
        return true;
    }
    if (!open) {
        if (lent) { lent = false; return_due = true; }
        /* The first try copies the settings back; the rest only repeat what
         * didn't reach the hardware. */
        if (return_due) return_due = !scope_return();
        return false;
    }
    if (!set_ok && (int32_t)(xTaskGetTickCount() - ready_at) >= 0) {
        const scope_loan_t want = { CH, RANGE_FIRST, COUPLING_AC, TIMEBASE };
        set_ok = scope_lend(&want);
        restart();
        return set_ok;
    }
    return set_ok && measure();
}

void alternator_ui_hold(void) { hold = !hold; }

/* ── drawing ─────────────────────────────────────────────────────────── */

static void draw_plot(const theme_t *th)
{
    int32_t sum = 0;
    int16_t lo = rec[0], hi = rec[0];
    for (uint32_t i = 0; i < N; i++) {
        sum += rec[i];
        if (rec[i] < lo) lo = rec[i];
        if (rec[i] > hi) hi = rec[i];
    }
    const int mean = (int)(sum / (int32_t)N);
    int half = hi - mean > mean - lo ? hi - mean : mean - lo;
    if (half < 8) half = 8;                     /* noise stays small */
    const int mid = PLOT_Y + PLOT_H / 2;
    int prev = mid;
    for (int x = 0; x < LCD_WIDTH; x++) {       /* 320 samples round the trigger */
        const int y = mid - (rec[352 + x] - mean) * (PLOT_H / 2 - 2) / half;
        int a = y, b = x ? prev : y;
        if (a > b) { const int t = a; a = b; b = t; }
        prev = y;
        lcd_fill_rect((uint16_t)x, PLOT_Y, 1, (uint16_t)(a - PLOT_Y), th->background);
        lcd_fill_rect((uint16_t)x, (uint16_t)a, 1, (uint16_t)(b - a + 1), th->ch1);
        if (b + 1 < PLOT_Y + PLOT_H)
            lcd_fill_rect((uint16_t)x, (uint16_t)(b + 1), 1,
                          (uint16_t)(PLOT_Y + PLOT_H - b - 1), th->background);
    }
}

static void line(uint16_t y, const char *s, uint16_t fg, const font_t *f)
{
    font_draw_string_box(0, y, LCD_WIDTH, s, fg, theme_get()->background, f, FONT_ALIGN_CENTER);
}

static void volts_text(char *b, size_t n, float v, const char *what)
{
    if (v < 1.0f) snprintf(b, n, "%d mV %s", (int)(v * 1000.0f + 0.5f), what);
    else          snprintf(b, n, "%.2f V %s", (double)v, what);
}

void draw_alternator_values(void)
{
    const theme_t *th = theme_get();
    const char *head = "Reading...", *why = "";
    uint16_t col = th->text_primary;
    char a[24] = "", b[24] = "", c[56];

    if (!set_ok) {
        head = "Scope not ready";
        col = th->warning;
    } else if (have) {
        switch (verdict) {
        case ALT_NO_RIPPLE: head = "No ripple";
                            why = "Engine off, or CH1 not connected?"; break;
        case ALT_NORMAL:    head = "Looks normal";  col = th->success;
                            why = "Small, even pulses"; break;
        case ALT_RAISED:    head = "A bit high";    col = th->highlight;
                            why = "Compare idle and 2000 rpm, lights on"; break;
        case ALT_UNEVEN:    head = "Uneven pulses"; col = th->warning;
                            why = "A diode or a winding may be bad"; break;
        case ALT_HIGH:      head = "High ripple";   col = th->warning;
                            why = "300 mV or more is the fault range"; break;
        }
        if (railed) { why = "Too large for this screen"; }
    }
    line(48, head, col, &font_large);
    line(76, why, th->text_secondary, &font_medium);
    if (have) {
        volts_text(a, sizeof a, res.rms_v, "RMS");
        volts_text(b, sizeof b, res.pp_v, "p-p");
        if (res.hz > 0.0f) snprintf(c, sizeof c, "%s   %d Hz", b, (int)(res.hz + 0.5f));
        else               snprintf(c, sizeof c, "%s", b);
        line(94, a, th->text_primary, &font_large);
        line(121, c, th->text_secondary, &font_medium);
        draw_plot(th);
    } else {
        lcd_fill_rect(0, 94, LCD_WIDTH, PLOT_Y + PLOT_H - 94, th->background);
    }
    snprintf(c, sizeof c, "CH1 %s on the battery   OK: %s",
             scope_state_get()->ch1.probe == PROBE_10X ? "10X" : "1X", hold ? "run" : "hold");
    line(207, c, th->text_secondary, &font_small);
}

void draw_alternator_screen(void)
{
    const theme_t *th = theme_get();
    lcd_fill_rect(0, 16, LCD_WIDTH, LCD_HEIGHT - 32, th->background);
    font_draw_string_center(LCD_WIDTH / 2, 20, "Alternator Ripple", th->text_primary,
                            th->background, &font_large);
    draw_alternator_values();
}

/* `ui alternator`: the numbers on the screen, for bench scripts. */
void alternator_ui_report(char *out, uint32_t n)
{
    snprintf(out, n, "alternator: open=%d set=%d have=%d range=%u rms_mv=%.1f pp_mv=%.1f "
                     "hz=%.1f purity=%.3f shape=%d verdict=%d rail=%d\r\n",
             lent, set_ok, have, (unsigned)range_now(), (double)(res.rms_v * 1000.0f),
             (double)(res.pp_v * 1000.0f), (double)res.hz, (double)res.purity,
             (int)res.shape, (int)verdict, railed);
}
