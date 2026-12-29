/*
 * OpenScope 2C53T: the autoset run. See scope_autoset.h and ui/autoset.h.
 *
 * Ported from s00500's fork (EXP-90), without its 0 V model (EXP-89), which
 * main does not have. What that changes here:
 *
 *   - Ranges are searched by measurement, not predicted from volts: a span in
 *     counts scales by the gain ratio, and a more sensitive range is tried and
 *     kept only if a capture on it sits inside the converter
 *     (autoset_vert_next). Usually one or two steps more than the fork.
 *   - No Position is set: the default trace autofits to its band, and
 *     channel_state.position does not move a live trace on main.
 *   - The trigger level is the record's middle in counts (as Level 50%).
 *   - A flat record cannot be told apart as "a DC level" or "nothing
 *     connected" without a 0 V reference. A flat channel goes back to the
 *     range it started on if that range held its level inside the converter;
 *     if the start range clipped (a DC level too big for it), it keeps the
 *     most sensitive range the level fits on.
 */
#include "scope_autoset.h"

#include "autoset.h"
#include "fpga.h"
#include "scope_cal.h"
#include "scope_mask.h"
#include "scope_record.h"
#include "scope_state.h"
#include "scope_timebase.h"
#include "settings_store.h"
#include "ui.h"

#include "task.h"
#include <stdio.h>
#include <string.h>

typedef enum { AS_OFF = 0, AS_VERT, AS_FREQ, AS_VERT2 } as_phase_t;

#define AS_N            ((uint16_t)(FPGA_ADC_BUF_SIZE - SCOPE_RECORD_HEAD_SKIP))
#define AS_VERT_ITERS   8u
#define AS_TB_NONE      0xFFu
/* The first vertical pass runs at 5 kS/s at the slowest (205 ms a record),
 * not at a slower start timebase: a 500 S/s record takes 2 s per step. */
#define AS_VERT_TB_SLOWEST  0x11u
#define AS_APPLY_MS     2000u   /* a refused timebase write is retried this long */
#define AS_RETRY_MAX    30u     /* service ticks (<= 100 ms) on one capture   */

static struct {
    as_phase_t     phase;
    uint32_t       gen_wait;        /* measure once the generation reaches this */
    TickType_t     deadline;
    uint8_t        iter, fidx, nfreq, retries;
    uint8_t        tb_start, want_tb, src;   /* src: 1/2, 0 = none */
    uint8_t        r_start[2];
    bool           start_fit[2];    /* the start range held the level in band */
    bool           seen[2];         /* start_fit is known                     */
    bool           settled[2], has[2];
    autoset_vert_t vert[2];
    uint8_t        span[2];
    float          mid[2];          /* counts */
    float          hz;
} as;

static scope_state_t *ss_(void) { return scope_state_get(); }
static channel_state_t *chs(uint8_t ch) { return ch == 2u ? &ss_()->ch2 : &ss_()->ch1; }
static bool ch_on(uint8_t ch) { return chs(ch)->enabled; }

/* Peak to peak at most this many divisions (32 counts each). The default
 * trace autofits, so this only buys resolution: about 85 % of the converter.
 * In the true-scale view (`fpga scope graticule true`) both channels share
 * the screen, so each gets about 85 % of a half, as in the fork. */
static float target_div(void)
{
    return (ss_()->true_scale && ch_on(1) && ch_on(2)) ? 2.8f : 5.5f;
}

/* Two commits after now: the first may hold a capture from before the change. */
static void wait_fresh(void)
{
    const float fs = scope_timebase_sample_rate(ss_()->timebase_idx);
    /* Without a trigger AUTO asks the FPGA for whole records (EXP-104), and two
     * of them took 1.6 to 1.7 s on the bench: 1.5 s here gave up on every
     * signal (2026-12-29). fpga_acq_seek_hurry_set() shortens it; this is
     * the limit, not the wait. */
    uint32_t ms = 4000u;
    if (fs > 0.0f)
        ms += (uint32_t)(2.0f * (float)FPGA_ADC_BUF_SIZE * 1000.0f / fs);
    const uint32_t g = fpga_acq_frame_generation();
    as.gen_wait = ((g + 1u) & ~1u) + 4u;
    as.retries = 0u;
    as.deadline = xTaskGetTickCount() + pdMS_TO_TICKS(ms);
}

/* Ask for a timebase; service() applies it (fpga_apply_timebase can refuse
 * while the acquisition task will not park) and then waits for captures. */
static void want_timebase(uint8_t code)
{
    as.want_tb = code;
    as.deadline = xTaskGetTickCount() + pdMS_TO_TICKS(AS_APPLY_MS);
}

/* Levels of a channel's record, read in place under the generation check
 * (no copy: RAM is tight). False if a commit kept landing mid-read. */
static bool measure(uint8_t ch, autoset_stats_t *st, float *cps)
{
    const volatile uint8_t *b = (ch == 2u) ? fpga_get_ch2_buf() : fpga_get_ch1_buf();
    if (b == NULL || !fpga_data_ready())
        return false;
    for (int a = 0; a < 3; a++) {
        const uint32_t g0 = fpga_acq_frame_generation();
        if (g0 & 1u)
            continue;
        const uint8_t *p = (const uint8_t *)b + SCOPE_RECORD_HEAD_SKIP;
        autoset_stats(p, AS_N, st);
        if (cps)
            *cps = autoset_cycles_per_sample(p, AS_N, st->lo, st->hi);
        if (fpga_acq_frame_generation() == g0)
            return true;
    }
    return false;
}

/* The relays and the setting together, as the arrow keys do it. */
static void set_range(uint8_t ch, uint8_t r)
{
    channel_state_t *c = chs(ch);
    if (c->vdiv_idx == r)
        return;
    if (fpga_apply_vdiv(ch, r))
        c->vdiv_idx = r;
}

static void finish(QueueHandle_t dq, const char *msg)
{
    as.phase = AS_OFF;
    as.want_tb = AS_TB_NONE;
    scope_show_popup(msg);
    /* The result is saved like a key press (settings_store.h). */
    const uint32_t now = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    settings_store_note_change(now);
    (void)settings_store_service(now);
    uint8_t cmd = DCMD_REDRAW_ALL;
    xQueueSend(dq, &cmd, 0);
}

typedef enum { VS_RETRY = 0, VS_MORE, VS_DONE } vert_result_t;

/* One vertical pass over the channels not yet settled. Both channels are
 * measured before either range moves, so a torn read retries the whole pass
 * on the next tick instead of judging one channel on a stale record. */
static vert_result_t vert_step(void)
{
    autoset_stats_t sts[2];
    for (uint8_t ch = 1u; ch <= 2u; ch++) {
        const uint8_t i = (uint8_t)(ch - 1u);
        if (ch_on(ch) && !as.settled[i] && !measure(ch, &sts[i], NULL))
            return VS_RETRY;            /* a commit in the way: next tick */
    }
    /* On the last pass a range is not moved any more: it would be left
     * unmeasured, and the trigger level is taken from its record. */
    const bool last = (as.iter + 1u >= AS_VERT_ITERS);
    bool done = true;
    for (uint8_t ch = 1u; ch <= 2u; ch++) {
        const uint8_t i = (uint8_t)(ch - 1u);
        if (!ch_on(ch) || as.settled[i])
            continue;
        const autoset_stats_t st = sts[i];
        const uint8_t r = chs(ch)->vdiv_idx;
        if (!as.seen[i] && r == as.r_start[i]) {
            as.start_fit[i] = autoset_in_band(&st);
            as.seen[i] = true;
        }
        as.span[i] = (uint8_t)(st.hi - st.lo);
        as.mid[i] = ((float)st.lo + (float)st.hi) / 2.0f;
        as.has[i] = autoset_in_band(&st) && autoset_has_swing(ch, r, st.lo, st.hi);
        const uint8_t next = autoset_vert_next(&as.vert[i], ch, r, &st, target_div());
        if (next == r || last) {
            as.settled[i] = true;
        } else {
            set_range(ch, next);
            done = false;
        }
    }
    as.iter++;
    return done ? VS_DONE : VS_MORE;
}

/* The channel to trigger on and count: the source if it has a swing, else
 * the other one if it does, else the source anyway (to look for one). */
static uint8_t pick_source(void)
{
    const uint8_t cur = (ss_()->trigger.source == TRIG_SRC_CH2) ? 2u : 1u;
    const uint8_t oth = (cur == 1u) ? 2u : 1u;
    if (ch_on(cur) && as.has[cur - 1u]) return cur;
    if (ch_on(oth) && as.has[oth - 1u]) return oth;
    return ch_on(cur) ? cur : oth;
}

static void start_vert(as_phase_t p)
{
    as.phase = p;
    as.iter = 0u;
    for (uint8_t i = 0; i < 2u; i++) {
        as.settled[i] = false;
        autoset_vert_init(&as.vert[i]);
    }
}

static void freq_step(void)
{
    /* Both channels: the first pass can see a flat record on a signal that
     * aliases at its rate (10 kHz at 5 kS/s), and then src is only a guess.
     * A swing is required, so noise is not counted. */
    const float fs = scope_timebase_sample_rate(ss_()->timebase_idx);
    float hz[2] = { 0.0f, 0.0f };
    for (uint8_t ch = 1u; ch <= 2u; ch++) {
        autoset_stats_t st;
        float cps = 0.0f;
        if (!ch_on(ch))
            continue;
        if (!measure(ch, &st, &cps))
            return;                     /* next tick (service() bounds it) */
        if (cps * (float)AS_N >= 3.0f && fs > 0.0f &&
            autoset_has_swing(ch, chs(ch)->vdiv_idx, st.lo, st.hi))
            hz[ch - 1u] = cps * fs;
    }
    if (hz[as.src - 1u] <= 0.0f && !as.has[as.src - 1u] && hz[2u - as.src] > 0.0f)
        as.src = (uint8_t)(3u - as.src);
    if (hz[as.src - 1u] > 0.0f) {
        as.hz = hz[as.src - 1u];
    } else if (++as.fidx < as.nfreq) {
        want_timebase(autoset_freq_codes[as.fidx]);
        return;
    } else {
        as.hz = 0.0f;                   /* DC or slower than the ladder */
    }
    const uint8_t code = autoset_pick_timebase(as.hz);
    start_vert(AS_VERT2);
    /* The second pass re-checks only what has something to show: a flat
     * channel keeps its first-pass result (finish_ok decides about it), so a
     * slow final timebase is not spent zooming into noise. The counted
     * channel is re-checked even if the first pass saw no swing on it (a
     * fast signal averaged flat at the start timebase). */
    for (uint8_t i = 0; i < 2u; i++)
        as.settled[i] = !as.has[i] && !(as.hz > 0.0f && i == (uint8_t)(as.src - 1u));
    want_timebase(code == 0xFFu ? as.tb_start : code);
}

/* Trigger source to src (1/2): the register first, the setting only if it
 * took (as the Slope key does it). */
static bool source_to(uint8_t src)
{
    scope_state_t *ss = ss_();
    const trigger_source_t want = (src == 2u) ? TRIG_SRC_CH2 : TRIG_SRC_CH1;
    const uint8_t reg = (src == 2u) ? 1u : 0u;
    if (fpga_acq_trig_source_get() == reg && ss->trigger.source == want)
        return true;
    if (!fpga_apply_trigger_source(reg))
        return false;
    ss->trigger.source = want;
    return true;
}

static void finish_ok(QueueHandle_t dq)
{
    scope_state_t *ss = ss_();
    bool any = false, kept = false;
    for (uint8_t ch = 1u; ch <= 2u; ch++) {
        const uint8_t i = (uint8_t)(ch - 1u);
        if (!ch_on(ch))
            continue;
        if (as.has[i]) {
            any = true;
        } else if (as.start_fit[i]) {
            set_range(ch, as.r_start[i]);   /* flat, and it fitted: leave it */
        } else if (chs(ch)->vdiv_idx != as.r_start[i]) {
            kept = true;                    /* a level the start range clipped */
        }
    }
    if (!any) {
        if (ss->timebase_idx != as.tb_start && fpga_apply_timebase(as.tb_start))
            ss->timebase_idx = as.tb_start;
        finish(dq, kept ? "Autoset: no swing, DC?" : "Autoset: no signal");
        return;
    }

    const uint8_t src = pick_source();
    bool trig_ok = source_to(src);
    ss->trigger.mode = TRIG_AUTO;
    if (trig_ok) {
        const int32_t q4 = autoset_trigger_q4(as.mid[src - 1u], (int)(-FPGA_ADC_OFFSET),
                                              fpga_acq_fine_level());
        trig_ok = fpga_apply_trigger_q4(q4);
    }

    char v[12], t[12], pb[32];
    scope_cal_range_label(src, chs(src)->vdiv_idx, v, sizeof(v));
    scope_timebase_label(ss->timebase_idx, t, sizeof(t));
    if (trig_ok)
        snprintf(pb, sizeof(pb), "Auto: CH%u %.8s %.8s", (unsigned)src, v, t);
    else
        snprintf(pb, sizeof(pb), "Auto: trigger NOT SET");
    finish(dq, pb);
}

void scope_autoset_status(char *out, unsigned n)
{
    static const char *const names[] = { "off", "vert", "freq", "vert2" };
    snprintf(out, n, "phase %s iter %u fidx %u/%u hz %ld src %u tb 0x%02X want 0x%02X | "
             "ch1 r%u span %u mid %d swing %u set %u floor %u | "
             "ch2 r%u span %u mid %d swing %u set %u floor %u | gen %lu wait %lu",
             names[as.phase < 4 ? as.phase : 0], (unsigned)as.iter, (unsigned)as.fidx,
             (unsigned)as.nfreq, (long)as.hz, (unsigned)as.src,
             (unsigned)ss_()->timebase_idx, (unsigned)as.want_tb,
             (unsigned)chs(1)->vdiv_idx, (unsigned)as.span[0], (int)as.mid[0],
             (unsigned)as.has[0], (unsigned)as.settled[0], (unsigned)as.vert[0].floor,
             (unsigned)chs(2)->vdiv_idx, (unsigned)as.span[1], (int)as.mid[1],
             (unsigned)as.has[1], (unsigned)as.settled[1], (unsigned)as.vert[1].floor,
             (unsigned long)fpga_acq_frame_generation(), (unsigned long)as.gen_wait);
}

bool scope_autoset_busy(void)
{
    return as.phase != AS_OFF;
}

void scope_autoset_cancel(void)
{
    as.phase = AS_OFF;
    as.want_tb = AS_TB_NONE;
}

bool scope_autoset_start(QueueHandle_t dq)
{
    scope_state_t *ss = ss_();
    if (current_mode != MODE_OSCILLOSCOPE)
        return false;
#ifdef FEATURE_FFT
    if (scope_view != SCOPE_VIEW_TIME)
        return false;
#endif
    uint8_t cmd = DCMD_REDRAW_ALL;
    if (!ch_on(1) && !ch_on(2)) {
        scope_show_popup("Autoset: no channel on");
        xQueueSend(dq, &cmd, 0);
        return true;
    }
    memset(&as, 0, sizeof as);
    as.want_tb = AS_TB_NONE;
    as.tb_start = ss->timebase_idx;
    as.r_start[0] = ss->ch1.vdiv_idx;
    as.r_start[1] = ss->ch2.vdiv_idx;
    /* It needs captures, whatever the level: RUN, AUTO, and a held mask
     * failure released (as OK does). */
    if (scope_mask_hold_active())
        (void)scope_mask_post(SCOPE_MASK_REQ_RELEASE, 0, 0, 0);
    ss->running = true;
    ss->trigger.mode = TRIG_AUTO;
    start_vert(AS_VERT);
    if (as.tb_start > AS_VERT_TB_SLOWEST && as.tb_start < SCOPE_TIMEBASE_CODE_COUNT)
        want_timebase(AS_VERT_TB_SLOWEST);
    else
        wait_fresh();
    scope_show_popup("Autoset...");
    xQueueSend(dq, &cmd, 0);
    return true;
}

void scope_autoset_service(QueueHandle_t dq)
{
    fpga_acq_seek_hurry_set(as.phase != AS_OFF);
    if (as.phase == AS_OFF)
        return;
    bool away = (current_mode != MODE_OSCILLOSCOPE);
#ifdef FEATURE_FFT
    away = away || (scope_view != SCOPE_VIEW_TIME);
#endif
    if (away) {
        scope_autoset_cancel();
        return;
    }

    if (as.want_tb != AS_TB_NONE) {
        if (as.want_tb == ss_()->timebase_idx || fpga_apply_timebase(as.want_tb)) {
            ss_()->timebase_idx = as.want_tb;
            as.want_tb = AS_TB_NONE;
            wait_fresh();
        } else if ((int32_t)(xTaskGetTickCount() - as.deadline) >= 0) {
            finish(dq, "Autoset: H NOT SET");
        }
        return;
    }

    const uint32_t g = fpga_acq_frame_generation();
    if ((int32_t)(g - as.gen_wait) < 0) {
        if ((int32_t)(xTaskGetTickCount() - as.deadline) >= 0)
            finish(dq, "Autoset: no capture");
        return;
    }
    /* A read a commit keeps tearing is retried on the next tick, a few
     * seconds at most; every step that changes something resets this. */
    if (++as.retries > AS_RETRY_MAX) {
        finish(dq, "Autoset: no capture");
        return;
    }

    vert_result_t vr;
    switch (as.phase) {
    case AS_VERT:
        vr = vert_step();
        if (vr != VS_DONE) {
            if (vr == VS_MORE)
                wait_fresh();
            return;
        }
        as.src = pick_source();
        /* Nothing seen on either channel: look down to 5 kS/s only (a
         * signal slower than ~15 Hz that showed no swing at all is rare,
         * and 500 S/s costs 4 s of captures). */
        as.nfreq = (as.has[0] || as.has[1]) ? (uint8_t)AUTOSET_FREQ_CODE_COUNT
                                            : (uint8_t)(AUTOSET_FREQ_CODE_COUNT - 1u);
        as.fidx = 0u;
        as.phase = AS_FREQ;
        want_timebase(autoset_freq_codes[0]);
        break;
    case AS_FREQ:
        freq_step();
        break;
    case AS_VERT2:
        vr = vert_step();
        if (vr != VS_DONE) {
            if (vr == VS_MORE)
                wait_fresh();
            return;
        }
        finish_ok(dq);
        break;
    default:
        scope_autoset_cancel();
        break;
    }
}
