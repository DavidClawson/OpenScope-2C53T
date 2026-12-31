/*
 * OpenScope 2C53T - Input Handler
 *
 * All button-to-action mapping logic lives here.
 * The input task (in main.c) handles GPIO polling and debounce,
 * then calls input_handle_button() for the actual logic.
 *
 * Integrated features from 4 agent worktrees:
 *   - Cursor measurement mode (TRIGGER toggles, arrows move cursors)
 *   - Meter sub-modes (LEFT/RIGHT cycle, SELECT resets min/max/avg)
 *   - Signal gen: amplitude stepping, duty cycle, frequency presets
 *   - Math channel, persistence, component tester (settings sub-menus)
 */

#include "../ui/scope_mask.h"
#include "input_handler.h"
#include "ui.h"
#include "softkey.h"
#include "scope_softkey.h"
#include "scope_strip.h"
#include "lcd.h"
#include "font.h"
#include "scope_state.h"
#include "scope_layout.h"
#include "scope_cal.h"
#include "../ui/scope_timebase.h"
#include "../dsp/trig_pos.h"
#include "../dsp/trig_level.h"
#include "signal_gen.h"
#include "theme.h"
#include "math_channel.h"
#include "component_test.h"
#include "persistence.h"
#include "shared_mem.h"
#ifdef FEATURE_FFT
#include "fft_live.h"
#endif
#include "fpga.h"
#include "meter_autoselect.h"
#include "at32f403a_407.h"
#include "button_scan.h"
#include "settings_store.h"
#include "power.h"
#include "auto_off.h"
#include "usb_debug.h"
#include "task.h"
#include <stdio.h>
#include <string.h>

/* MENU is bit 9 in the raw button-scan state (button_scan.c). */
#define BTN_SCAN_MENU_MASK  0x0200u

/* ── Settings persistence hooks ──────────────────────────────────────
 * The input task is the only thing that changes settings, so it is also what
 * decides when they are written. See settings_store.h for the policy; the
 * short version is "debounced settle, plus a flush at deliberate boundaries".
 * The FreeRTOS tick is 1 kHz (configTICK_RATE_HZ), so ticks are milliseconds. */
static uint32_t settings_now_ms(void)
{
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

#ifdef FEATURE_FFT
#include "fft.h"
#include "fft_test_signals.h"
#endif

/* ═══════════════════════════════════════════════════════════════════
 * Oscilloscope settings Left/Right handler
 * ═══════════════════════════════════════════════════════════════════ */

static void channel_cycle_coupling(uint8_t ch, channel_state_t *c, const char *name,
                                   char *pb, size_t n);

/* The mode MENU goes back to from Settings: the one it was opened from. */
static device_mode_t settings_return = MODE_OSCILLOSCOPE;

void input_enter_mode(device_mode_t m)
{
    meter_autoselect_cancel();
    if (m >= MODE_COUNT) return;
    if (m == current_mode) {
        if (m == MODE_SETTINGS) {           /* back to the top of the menu, like MENU */
            settings_depth = 0;
            settings_sub_selected = 0;
        }
        return;
    }
    if (current_mode == MODE_OSCILLOSCOPE)
        scope_menu_reset();                 /* come back to the main bar */
    scope_bars_hide();
    if (m == MODE_SETTINGS) {
        settings_return = current_mode;
        settings_selected = 0;
        settings_depth = 0;
    }
    current_mode = m;
    /* Tell the FPGA which mode we're entering.
     * Each mode needs different FPGA commands and analog MUX config. */
    if (current_mode == MODE_MULTIMETER) {
        fpga_request_meter_mode(meter_submode);   /* background: no frozen buttons */
    } else if (current_mode == MODE_SIGNAL_GEN) {
        fpga_enter_siggen_mode();
    } else if (current_mode == MODE_OSCILLOSCOPE) {
        fpga_enter_scope_mode();
    } else {
        GPIOC->clr = (1U << 11);  /* PC11 LOW — meter disable */
    }
}

static void osc_settings_adjust(int dir)
{
    scope_state_t *ss = scope_state_get();
    /* Coupling, probe, trigger mode and edge left this menu on 2026-12-29:
     * the CH1/CH2 and Trigger softkeys have them (#146). Here they had
     * also bypassed scope_cycle_trigger_mode(). */
    switch (settings_sub_selected) {
    case 0: /* Vertical: Fixed (grid == volts/div) / Autofit; two states, so dir is moot */
        ss->true_scale = !ss->true_scale;
        break;
    case 1: /* CH1 20M Limit -- no hardware path known; see the menu row */
        ss->ch1.bw_limit = false;
        break;
    case 2: /* CH2 20M Limit -- no hardware path known; see the menu row */
        ss->ch2.bw_limit = false;
        break;
    case 3: /* Softkeys: Always / Auto-hide / Off (scope_layout.h) */
        scope_bars_mode_set((scope_bars_mode_t)((scope_bars_mode_get() + SCOPE_BARS_MODE_COUNT + dir)
                                                % SCOPE_BARS_MODE_COUNT));
        break;
    }
}

/* ═══════════════════════════════════════════════════════════════════
 * Settings OK handler
 * ═══════════════════════════════════════════════════════════════════ */

void input_handle_settings_ok(void)
{
    scope_state_t *ss = scope_state_get();

    if (settings_depth == 0) {
        switch (settings_selected) {
        case 0: /* Oscilloscope Settings -- enter sub-menu */
            settings_depth = 1;
            settings_sub_selected = 0;
            break;
        case 2: /* Auto Shutdown -- cycle Off/5/10/15/30/60 min */
            auto_off_step(1);
            break;
        case 3: /* Display Mode -- cycle theme */
            theme_cycle();
            break;
        case 4: /* Math Channel -- enter math sub-menu */
            settings_depth = 3;
            settings_sub_selected = 0;
            break;
        case 5: /* Component Tester -- enter component test screen */
            settings_depth = 4;
            comp_test_init();
            break;
        case 6: /* Bode Plot -- enter bode screen */
            settings_depth = 6;
            break;
        case 7: /* Startup on Boot -- cycle target mode */
            startup_mode_adjust(1);
            break;
        case 8: /* About -- display info screen */
            settings_depth = 2;
            break;
        case 9: /* FPGA SPI Scanner -- brute-force activation sweep */
            {
                extern void fpga_scanner_run(void);
                fpga_scanner_run();
            }
            break;
        case 10: /* Firmware Update -- reboot into DFU bootloader */
            {
                extern void dfu_request_reboot(void);
                /* Deliberate boundary: we are about to reboot, so anything
                 * still inside the settle window would be lost. */
                (void)settings_store_flush(settings_now_ms());
                dfu_request_reboot();
            }
            break;
        default:
            break;
        }
    } else if (settings_depth == 1) {
        /* Oscilloscope settings sub-menu */
        switch (settings_sub_selected) {
        /* 20M limit: refused. Its only consumer was an unobeyed USART bit,
         * so it was label-only in every build (EXP-70 audit). */
        case 0: osc_settings_adjust(1); break;     /* Vertical */
        case 1: ss->ch1.bw_limit = false; break;
        case 2: ss->ch2.bw_limit = false; break;
        case 3: osc_settings_adjust(1); break;     /* Softkeys */
        default: break;
        }
    } else if (settings_depth == 2) {
        /* About screen -- OK goes back */
        settings_depth = 0;
    } else if (settings_depth == 3) {
        /* Math channel sub-menu */
        if (settings_sub_selected == 0) {
            /* Math Channel: cycle Off -> A+B -> A-B -> A*B -> ... -> Off */
            if (!math_enabled) {
                math_enabled = true;
                math_op = 0;
            } else if (math_op < MATH_COUNT - 1) {
                math_op++;
            } else {
                math_enabled = false;
                math_op = 0;
            }
        } else if (settings_sub_selected == 1) {
            /* Persistence: toggle on/off with pool lifecycle */
            persist_enabled = !persist_enabled;
            if (persist_enabled) {
                /* Persistence needs the pool — evicts FFT if active */
                if (fft_is_initialized())
                    fft_deinit();
                persist_init();
                persist_set_mode(PERSIST_MEDIUM);
            } else {
                persist_deinit();
            }
        } else if (settings_sub_selected == 2) {
            /* Back */
            settings_depth = 0;
        }
    } else if (settings_depth == 4) {
        /* Component tester: OK = enter resistor calculator */
        settings_depth = 5;
        resistor_calc_init();
    } else if (settings_depth == 5) {
        /* Resistor calculator: OK = back to component tester */
        settings_depth = 4;
    } else if (settings_depth == 6) {
        /* Bode plot: OK = back to settings */
        settings_depth = 0;
    }
}

/* ═══════════════════════════════════════════════════════════════════
 * Helper: send a display command
 * ═══════════════════════════════════════════════════════════════════ */

static void send_cmd(QueueHandle_t q, uint8_t cmd)
{
    xQueueSend(q, &cmd, 0);
}

volatile bool scope_trig_level_focus = false;
volatile bool scope_hpos_focus = false;
/* The Arrows key's "Mask tol" stage, offered only while a mask exists:
 * UP/DOWN = vertical tolerance, LEFT/RIGHT = horizontal. (Stop-on-fail is
 * a step of Measure > Mask since 2026-12-16.) */
volatile bool scope_mask_focus = false;

/* Helper: show popup and send redraw */
static void popup_and_redraw(QueueHandle_t q, const char *text)
{
    scope_show_popup(text);
    uint8_t cmd = DCMD_REDRAW_ALL;
    send_cmd(q, cmd);
}

/* Arrows > Position: move the trigger one step. The popup gives the time from
 * the trigger to the middle of the screen; the marker at the top shows where
 * the trigger actually landed. Off the screen only with our own FPGA design. */
static void trig_position_move(int dir, char *pb, size_t n)
{
    scope_trig_x_set(trig_pos_step(scope_trig_x(), dir, fpga_acq_pos_supported()));
    trig_pos_label(scope_trig_x(), scope_timebase_seconds_per_sample(scope_state_get()->timebase_idx),
                   pb, (uint32_t)n);
}

/* CH1/CH2: DC <-> AC on the real relay. The label changes only if the relay
 * did (fpga_apply_coupling verifies by readback), so the popup and the info
 * bar can no longer say "AC" over a DC-coupled input -- which they did, on
 * every build, until 2026-10-03. GND is out of the cycle: no hardware ground
 * path is known, and a GND label over a live input would be the same lie. */
static void channel_cycle_coupling(uint8_t ch, channel_state_t *c, const char *name,
                                   char *pb, size_t n)
{
    coupling_t next = (c->coupling == COUPLING_DC) ? COUPLING_AC : COUPLING_DC;
    if (fpga_apply_coupling(ch, (uint8_t)next)) {
        c->coupling = next;
        snprintf(pb, n, "%s %s", name, coupling_labels[next]);
    } else {
        snprintf(pb, n, "%s %s NOT SET", name, coupling_labels[next]);
    }
}

/* ── Mask pass/fail from the buttons (docs/specs/scope/mask-pass-fail.md) ──
 *
 * Every change is a request the acquisition task applies (scope_mask.h). The
 * popup reports what the mask says AFTER the acknowledgement -- the applied
 * tolerance, not the one asked for -- and says NOT SET when no ack arrives
 * (the inert-controls lesson: report the wire, not the setter's intent).
 * The wait is bounded at ~100 ms; the acquisition loop services requests
 * every poll (~30 ms). */
/* Teach, clear and stop-on-fail only: rare presses, whose popup and next
 * state depend on the request having been applied. The acquisition task can
 * sleep fill + 100 ms after a handover (~180 ms at 12.5 kS/s), longer than
 * the 100 ms this used to wait, so a late ack read as "NOT SET" and the next
 * press decided from the old state; 600 ms covers the calibrated timebases
 * (2026-12-16). The tolerance keys post without blocking (mask_adjust_tol). */
static bool mask_req(scope_mask_req_t k, uint8_t a, uint8_t b, uint16_t n)
{
    uint32_t seq = scope_mask_post(k, a, b, n);
    for (int i = 0; i < 120; i++) {
        if (scope_mask_acked(seq)) return true;
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    return false;
}

static bool mask_focus_active(void)
{
    if (scope_mask_focus && scope_mask_state() == MASK_PF_EMPTY)
        scope_mask_focus = false;          /* mask cleared under us */
    return scope_mask_focus;
}

/* tol_v steps of 2 counts (1/16 division), tol_h steps of 1 sample. The
 * popup shows the tolerance the mask reports after the ack. */
/* Consecutive presses build on the request still in flight, not on the
 * applied value (2026-10-06). The acquisition task can sleep fill + 100 ms
 * after a handover -- longer than mask_req's 100 ms wait -- so a second press
 * read the old tolerance and re-asked for the same step (mask_bench H: two
 * UPs from 8 landed on 10, 2 of 3 runs). The mailbox keeps only the newest
 * request, so posting on top of a pending one is exactly right. */
static uint32_t tol_pending_seq;
static uint8_t  tol_pending_v, tol_pending_h;

static void mask_adjust_tol(int dv, int dh, char *pb, size_t n)
{
    scope_mask_summary_t m;
    scope_mask_summary(&m);
    int base_v = m.tol_v, base_h = m.tol_h;
    if (tol_pending_seq && !scope_mask_acked(tol_pending_seq)) {
        base_v = tol_pending_v;
        base_h = tol_pending_h;
    }
    int v = base_v + dv, h = base_h + dh;
    if (v < 0) v = 0;
    if (v > 64) v = 64;
    if (h < 0) h = 0;
    if (h > (int)MASK_PF_HMAX) h = (int)MASK_PF_HMAX;
    tol_pending_v = (uint8_t)v;
    tol_pending_h = (uint8_t)h;
    tol_pending_seq = scope_mask_post(SCOPE_MASK_REQ_TOL, (uint8_t)v, (uint8_t)h, 0);
    for (int i = 0; i < 20 && !scope_mask_acked(tol_pending_seq); i++)
        vTaskDelay(pdMS_TO_TICKS(5));
    if (!scope_mask_acked(tol_pending_seq)) {
        /* Not lost: the acquisition task applies it on its next poll. */
        snprintf(pb, n, "Mask V%u H%u ...", (unsigned)v, (unsigned)h);
        return;
    }
    scope_mask_summary(&m);
    snprintf(pb, n, "Mask V%u H%u", (unsigned)m.tol_v, (unsigned)m.tol_h);
}

/* Teach when there is no mask, cancel a teach in progress, clear a finished
 * mask. From 2026-10-03 to 2026-12-21 this was AUTO in the scope time view;
 * now only the Mask softkey (scope_key_mask) uses it, and AUTO is left for
 * Autoset (#68). */
static void mask_auto_key(char *pb, size_t n)
{
    mask_pf_state_t st = scope_mask_state();
    if (st == MASK_PF_EMPTY) {
        /* A taught mask starts at the default, stop on a fail, whatever an
         * earlier mask was left at (b = 1, applied with the teach itself):
         * the Mask key's cycle (scope_key_mask) then always runs
         * Teach -> Stop -> On -> Off (2026-12-16). */
        if (!mask_req(SCOPE_MASK_REQ_TEACH, 0, 1u, 0)) {
            snprintf(pb, n, "MASK: NOT SET");
        } else if (scope_mask_teach_refusal() != NULL) {
            /* The refusals a user can cause, in words that fit 24 chars. */
            const char *why = scope_mask_teach_refusal();
            snprintf(pb, n, "%s", strstr(why, "CH2") ? "MASK: needs CH1 trig" :
                                  strstr(why, "heap") ? "MASK: no memory" :
                                  strstr(why, "channel") ? "MASK: no channel on" :
                                  "MASK: refused");
        } else {
            scope_mask_summary_t m;
            scope_mask_summary(&m);
            snprintf(pb, n, "MASK: teach %u", (unsigned)m.teach_target);
        }
    } else {
        bool ok = mask_req(SCOPE_MASK_REQ_CLEAR, 0, 0, 0);
        scope_mask_focus = false;
        snprintf(pb, n, "%s", !ok ? "MASK: NOT SET" :
                              st == MASK_PF_TEACHING ? "MASK: cancelled" : "MASK: off");
    }
}

/* ═══════════════════════════════════════════════════════════════════
 * Scope softkey actions (scope_softkey.c labels them; softkey UI P2)
 *
 * Each one shows its own popup; the dispatcher sends the redraw. They are
 * what MOVE/SELECT/TRIGGER/PRM did directly before 2026-12-15, moved behind
 * the bar so the label above a key and the key cannot disagree.
 * ═══════════════════════════════════════════════════════════════════ */

/* "Arrows": what UP/DOWN/LEFT/RIGHT adjust. The old MOVE cycle, plus one
 * rule it never had: while cursors are on they own the arrows (the arrow
 * handlers test them first), so cycling the focus underneath them changed a
 * label and nothing the user could see. The press hands the arrows back. */
void scope_key_arrows(void)
{
    scope_state_t *ss = scope_state_get();
    if (ss->cursor.mode != CURSOR_OFF) {
        ss->cursor.mode = CURSOR_OFF;
        scope_trig_level_focus = false;
        scope_hpos_focus = false;
        scope_mask_focus = false;
        scope_show_popup("Cursors off: V/div");
        return;
    }
    /* V/div -> Trig level (UP/DN) -> Position (UP/DN vertical, LT/RT
     * horizontal) -> Mask tolerance
     * (only while a mask exists). The level has had a control since
     * 2026-09-22; before that reg 0x08 had none. */
    if (mask_focus_active()) {
        scope_mask_focus = false;
        scope_show_popup("UP/DN: V/div  LT/RT: Time");
    } else if (!scope_trig_level_focus && !scope_hpos_focus) {
        scope_trig_level_focus = true;
        scope_show_popup("UP/DN: Trig level");
    } else if (scope_trig_level_focus) {
        scope_trig_level_focus = false;
        scope_hpos_focus = true;
        scope_show_popup("UD/LR: Position");
    } else if (scope_mask_state() != MASK_PF_EMPTY) {
        scope_hpos_focus = false;
        scope_mask_focus = true;
        scope_show_popup("UD/LR: Mask tolerance");
    } else {
        scope_hpos_focus = false;
        scope_show_popup("UP/DN: V/div  LT/RT: Time");
    }
}

void scope_key_coupling(void)
{
    scope_state_t *ss = scope_state_get();
    char pb[24];
    if (active_channel == 0) channel_cycle_coupling(0, &ss->ch1, "CH1", pb, sizeof(pb));
    else                     channel_cycle_coupling(1, &ss->ch2, "CH2", pb, sizeof(pb));
    scope_show_popup(pb);
}

/* Probe 1X/10X: scales every volts readout (scope_cal applies it). Silent
 * until 2026-10-03, when it also scaled nothing. */
void scope_key_probe(void)
{
    scope_state_t *ss = scope_state_get();
    channel_state_t *ch = (active_channel == 0) ? &ss->ch1 : &ss->ch2;
    char pb[24];
    scope_cycle_probe(ch);
    snprintf(pb, sizeof(pb), "CH%d probe %s", active_channel + 1, probe_labels[ch->probe]);
    scope_show_popup(pb);
}

bool    scope_key_acq_supported(void) { return fpga_acq_peak_supported(); }
uint8_t scope_key_acq_mode(void)      { return (uint8_t)fpga_acq_mode_requested(); }
uint8_t scope_key_acq_active(void)    { return (uint8_t)fpga_acq_mode_active(); }

/* Normal -> peak detect -> average, both channels (the FPGA has one setting). Present only
 * where the bitstream supports it (scope_softkey.c). */
void scope_key_acquire(void)
{
    static const char *const name[FPGA_ACQ_MODES] = { "Normal acquire", "Peak detect", "Averaging" };
    const fpga_acquire_t m = (fpga_acquire_t)(((unsigned)fpga_acq_mode_requested() + 1u) % FPGA_ACQ_MODES);
    scope_show_popup(!fpga_acq_mode_set(m) ? "Acquire: n/a" :
                     fpga_acq_mode_possible(m) ? name[m] :
                     m == FPGA_ACQ_PEAK ? "Peak: slower time/div" : "Average: slower time/div");
}

/* The acquisition task reads trigger.mode on every poll (fpga.c), so the
 * state IS the control; there is no register to push. */
void scope_key_trig_mode(void)
{
    scope_state_t *ss = scope_state_get();
    char pb[24];
    scope_cycle_trigger_mode(ss);
    snprintf(pb, sizeof(pb), "Trigger: %s", trigger_mode_labels[ss->trigger.mode]);
    scope_show_popup(pb);
}

/* Move the trigger source to `src` (0 CH1, 1 CH2): reg 0x06 first, the
 * setting only if the register took it, so the label never claims a source
 * the hardware is not using (the inert-controls lesson). */
static bool trig_source_to(uint8_t src)
{
    scope_state_t *ss = scope_state_get();
    if (fpga_acq_trig_source_get() == src &&
        ss->trigger.source == (src ? TRIG_SRC_CH2 : TRIG_SRC_CH1))
        return true;
    if (!fpga_apply_trigger_source(src))
        return false;
    ss->trigger.source = src ? TRIG_SRC_CH2 : TRIG_SRC_CH1;
    return true;
}

/* "Slope": source and edge on one key -- CH1 ^ -> CH1 v -> CH2 ^ -> CH2 v.
 * A channel that is off is skipped (it has nothing to trigger on). The
 * FPGA fires on either edge of the source (EXP-55); the edge is the MCU-side
 * filter in src/dsp/trig_edge.c; the source is reg 0x06 (since 2026-12-16). */
void scope_key_trig_slope(void)
{
    scope_state_t *ss = scope_state_get();
    char pb[24];
    uint8_t src = (ss->trigger.source == TRIG_SRC_CH2) ? 1u : 0u;
    trigger_edge_t edge = ss->trigger.edge;
    const bool on[2] = { ss->ch1.enabled, ss->ch2.enabled };

    if (edge == TRIG_RISING) {
        edge = TRIG_FALLING;
    } else {
        edge = TRIG_RISING;
        if (on[1u - src] || !on[src])
            src = (uint8_t)(1u - src);
        if (!on[src] && on[1u - src])
            src = (uint8_t)(1u - src);
    }
    ss->trigger.edge = edge;
    if (!trig_source_to(src)) {
        scope_show_popup("Trig source NOT SET");
        return;
    }
    snprintf(pb, sizeof(pb), "Trigger CH%u %s", (unsigned)src + 1u,
             edge == TRIG_RISING ? "rising" : "falling");
    scope_show_popup(pb);
}

/* A channel switched off cannot stay the trigger source: move it to the
 * other channel if that one is on (U01). */
static void trig_source_follow_channels(void)
{
    scope_state_t *ss = scope_state_get();
    const bool src2 = (ss->trigger.source == TRIG_SRC_CH2);
    if (src2 && !ss->ch2.enabled && ss->ch1.enabled)      (void)trig_source_to(0);
    else if (!src2 && !ss->ch1.enabled && ss->ch2.enabled) (void)trig_source_to(1);
}

/* The level the firmware recorded as written, not a recomputation: report the
 * wire, not the setter's intent. NULL = the write failed. */
static void trig_level_text(const char *what, char *pb, size_t n)
{
    if (what == NULL) snprintf(pb, n, "Trig level NOT SET");
    else scope_fmt_trig_level(pb, (unsigned)n, what, fpga_acq_trig_q4_get(), scope_key_trig_zero_q4(),
                              scope_key_trig_v_per_count());
}

/* UP/DOWN with the arrows on Position: the active channel's vertical
 * position, a fifth of a division a press (#146). It moves the offset
 * reference, so it only shows on the fixed scale: autofit would re-centre
 * the trace and hide it, so it is refused there rather than appear to do
 * nothing. The popup reads back what fpga.c holds, not the request. */
static void vpos_key(int dir, char *pb, size_t n)
{
    const scope_state_t *ss = scope_state_get();
    const uint8_t ch = active_channel ? 1u : 0u;
    const uint8_t r  = ch ? ss->ch2.vdiv_idx : ss->ch1.vdiv_idx;
    if (!ss->true_scale) {
        snprintf(pb, n, "V pos: Autofit is on");
        return;
    }
    const float cpd = scope_cal_counts_per_div((uint8_t)(ch + 1u), r);
    const bool ok = fpga_apply_vpos(ch, scope_vpos_step(fpga_vpos_get(ch), dir, cpd));
    if (!ok) {
        snprintf(pb, n, "CH%c pos NOT SET", ch ? '2' : '1');
        return;
    }
    const int t = scope_vpos_tenths(fpga_vpos_get(ch), cpd);
    int a = t < 0 ? -t : t;
    if (a > 999) a = 999;               /* the travel is about +-5 div; bounds the text */
    snprintf(pb, n, "CH%c pos %c%d.%d div", ch ? '2' : '1', t < 0 ? '-' : '+', a / 10, a % 10);
}

/* UP/DOWN on the level: one ADC code a press (an eighth while averaging),
 * faster while held. */
static void trig_level_key(int dir, char *pb, size_t n)
{
    static trig_level_run_t run;
    const uint32_t now = (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
    /* Stepped about the source's 0 V, so the round levels stay round when
     * the vertical position has moved it off code 156. */
    const int32_t q4 = trig_level_step_at(&run, fpga_acq_trig_q4_get(), dir, fpga_acq_fine_level(), now,
                                          scope_key_trig_zero_q4());
    trig_level_text(fpga_apply_trigger_q4(q4) ? "Trig level " : NULL, pb, n);
}

/* Level -> 50%: the middle of the trigger SOURCE's record span (reg 0x06,
 * the channel the comparator watches). The comparator fires at (reg 0x08 -
 * 28) in record units (EXP-53/56), so the level asked for is mid + 28. */
void scope_key_trig_50(void)
{
    const volatile uint8_t *b = fpga_acq_trig_source_get() ? fpga_get_ch2_buf()
                                                           : fpga_get_ch1_buf();
    char pb[24];
    if (!fpga_data_ready() || b == NULL) {
        scope_show_popup("Level 50%: no signal");
        return;
    }
    /* 1/256 counts: an averaged record has fractions, and far less noise. */
    const volatile int8_t *fr = fpga_acq_frac(b);
    int mn = 255 * 256, mx = 0;
    for (uint32_t i = 0; i < FPGA_ADC_BUF_SIZE; i++) {
        const int v = (int)b[i] * 256 + (fr ? fr[i] : 0);
        if (v < mn) mn = v;
        if (v > mx) mx = v;
    }
    if (mx - mn < (fr ? 1 : 8) * 256) {     /* nothing to centre on */
        scope_show_popup("Level 50%: flat signal");
        return;
    }
    int32_t q4 = ((mn + mx) / 2 - (int)FPGA_ADC_OFFSET * 256 + 8) / 16;
    if (!fpga_acq_fine_level()) q4 = (q4 + 8) & ~15;
    const bool ok = fpga_apply_trigger_q4(q4);
    trig_level_text(ok ? "Level 50%: " : NULL, pb, sizeof(pb));
    scope_show_popup(pb);
}

int32_t scope_key_trig_q4(void) { return fpga_acq_trig_q4_get(); }
int32_t scope_key_trig_zero_q4(void)
{
    return ((int32_t)TRIG_LEVEL_ZERO_CODE + fpga_vpos_get(fpga_acq_trig_source_get())) * 16;
}

/* The source the comparator watches (reg 0x06 as written), at the range its
 * channel is drawn at, so the volts match the trace the level is drawn on. */
float scope_key_trig_v_per_count(void)
{
    const scope_state_t *ss = scope_state_get();
    const uint8_t src = fpga_acq_trig_source_get();
    return scope_cal_volts_per_count((uint8_t)(src + 1u), src ? ss->ch2.vdiv_idx : ss->ch1.vdiv_idx);
}

void scope_key_cursors(void)
{
    static const char *const names[CURSOR_MODE_COUNT] = { "off", "Time", "Volt", "Time+Volt" };
    scope_state_t *ss = scope_state_get();
    char pb[24];
    scope_cursor_cycle_mode();
    snprintf(pb, sizeof(pb), "Cursors %s", names[ss->cursor.mode % CURSOR_MODE_COUNT]);
    scope_show_popup(pb);
}

/* Mask: Off -> Teach -> Stop (stop on a fail, the default a teach starts
 * at) -> On (keep testing) -> Off. Teaching, a press cancels. The Stop -> On
 * step is what the "Stop fail" key did until 2026-12-16. */
void scope_key_mask(void)
{
    char pb[24];
    mask_pf_state_t st = scope_mask_state();
    if (st != MASK_PF_EMPTY && st != MASK_PF_TEACHING) {
        scope_mask_summary_t m;
        scope_mask_summary(&m);
        if (m.stop_on_fail) {
            bool ok = mask_req(SCOPE_MASK_REQ_STOPFAIL, 0u, 0, 0);
            scope_mask_summary(&m);
            scope_show_popup(ok && !m.stop_on_fail ? "MASK: no stop on fail" : "Mask stop NOT SET");
            return;
        }
    }
    mask_auto_key(pb, sizeof(pb));
    scope_show_popup(pb);
}

/* Readout: the measurement strip's preset (scope_strip.h). */
void scope_key_readout(void)
{
    char pb[24];
    snprintf(pb, sizeof(pb), "Readout: %s", scope_strip_preset_name(scope_strip_preset_cycle()));
    scope_show_popup(pb);
}

#ifdef FEATURE_FFT
void scope_key_view(void)
{
    scope_view_t prev_view = scope_view;
    scope_view = (scope_view_t)((scope_view + 1) % SCOPE_VIEW_COUNT);

    /* Pool lifecycle: claim FFT pool when entering FFT views,
     * release when returning to time-domain */
    if (prev_view == SCOPE_VIEW_TIME && scope_view != SCOPE_VIEW_TIME) {
        /* Entering FFT view — claim pool */
        fft_config_t fft_cfg;
        fft_cfg.window         = FFT_WINDOW_HANNING;
        fft_cfg.sample_rate_hz = 44100.0f;
        fft_cfg.ref_level_db   = 0.0f;
        fft_cfg.db_range       = 80.0f;
        fft_cfg.peak_count     = 4;
        fft_cfg.avg_count      = 0;
        fft_cfg.max_hold       = false;
        fft_cfg.zoom_start_bin = 1;
        fft_cfg.zoom_end_bin   = FFT_BINS - 1;
        fft_init(&fft_cfg);
    } else if (prev_view != SCOPE_VIEW_TIME && scope_view == SCOPE_VIEW_TIME) {
        /* Returning to time-domain — release pool */
        fft_deinit();
    }
}

void scope_key_fft_window(void)
{
    static const char *const names[] = { "Rect", "Hann", "Hamming", "Blackman-Harris", "Flat top" };
    char pb[24];
    unsigned w = (unsigned)fft_cycle_window();
    snprintf(pb, sizeof(pb), "Window: %s", (w < 5u) ? names[w] : "?");
    scope_show_popup(pb);
}
#else
void scope_key_view(void) { }
void scope_key_fft_window(void) { }
#endif

/* ═══════════════════════════════════════════════════════════════════
 * Orderly power-off: the POWER hold and the auto power-off end here.
 * ═══════════════════════════════════════════════════════════════════ */

static void input_power_off(void) __attribute__((noreturn));
static void input_power_off(void)
{
    const theme_t *th = theme_get();
    const uint16_t bg = 0x0010;     /* the POWER countdown's background */

    ui_modal_active = true;
    lcd_fill_rect(60, 80, 200, 80, bg);
    font_draw_string_center(160, 110, "Goodbye!",
                            th->success, bg, &font_large);
    vTaskDelay(pdMS_TO_TICKS(500));

    /* Last chance to persist: an orderly power-off is the one place we
     * KNOW the settings are about to stop existing in RAM. Runs behind
     * the "Goodbye!" frame so its SPI2 traffic is invisible to the
     * user, and before the rail drops. */
    (void)settings_store_flush(settings_now_ms());

    /* PC9 LOW, then reset (stock does the same). On battery the rail
     * drops; on USB, where dropping PC9 alone used to hang on this frame,
     * the reset lands on the charge screen. */
    power_off();
}

/* ═══════════════════════════════════════════════════════════════════
 * Auto power-off (util/auto_off.h)
 *
 * The countdown overlay is drawn from this task under ui_modal_active, the
 * same way as the POWER hold countdown below, so the display task cannot
 * paint over it. It is repainted whole once a second, which also heals a
 * frame that slipped past the modal claim.
 * ═══════════════════════════════════════════════════════════════════ */

static bool     s_auto_off_shown;   /* the countdown overlay owns the screen */
static uint32_t s_auto_off_secs;    /* the second last drawn */

static void auto_off_hand_back(QueueHandle_t dq)
{
    s_auto_off_shown = false;
    ui_modal_active = false;
    send_cmd(dq, DCMD_REDRAW_ALL);
}

static void auto_off_draw(uint32_t secs)
{
    const theme_t *th = theme_get();
    const uint16_t bg = 0x0010;     /* the POWER countdown's background */
    char num[8];
    snprintf(num, sizeof(num), "%lu", (unsigned long)secs);
    lcd_fill_rect(60, 80, 200, 80, bg);
    font_draw_string_center(160, 86, "Auto power-off", th->warning, bg, &font_medium);
    font_draw_string_center(160, 108, num, th->text_primary, bg, &font_large);
    font_draw_string_center(160, 142, "Press any key to stay on",
                            th->text_secondary, bg, &font_small);
}

bool input_auto_off_activity(QueueHandle_t dq)
{
    (void)auto_off_kick(settings_now_ms());
    if (!s_auto_off_shown)
        return false;
    auto_off_hand_back(dq);
    return true;
}

void input_auto_off_service(QueueHandle_t dq)
{
    uint32_t left_ms = 0;
    switch (auto_off_check(settings_now_ms(), usb_debug_connected(), &left_ms)) {
    case AUTO_OFF_RUN:
        /* USB plugged in, or the setting changed, during the warning. */
        if (s_auto_off_shown)
            auto_off_hand_back(dq);
        return;

    case AUTO_OFF_WARN: {
        const uint32_t secs = (left_ms + 999u) / 1000u;
        if (!s_auto_off_shown) {
            /* Claim the screen; let a frame already in flight finish. */
            ui_modal_active = true;
            vTaskDelay(pdMS_TO_TICKS(120));
            s_auto_off_shown = true;
            s_auto_off_secs = 0u;
        }
        if (secs != s_auto_off_secs) {
            auto_off_draw(secs);
            s_auto_off_secs = secs;
        }
        return;
    }

    case AUTO_OFF_NOW:
    default:
        input_power_off();
    }
}

/* ═══════════════════════════════════════════════════════════════════
 * Main button dispatcher
 * ═══════════════════════════════════════════════════════════════════ */

uint8_t input_handle_button(button_id_t button, QueueHandle_t dq)
{
    scope_state_t *ss = scope_state_get();
    uint8_t cmd = DCMD_REDRAW_ALL;
    char pb[24];

    /* Softkeys (docs/specs/platform/softkey-ui.md): in the meter, the four
     * buttons under the screen do what the bar above them says. Caught here,
     * before the per-button cases, so the meter never falls into another
     * mode's meaning for MOVE/SELECT/TRIGGER/PRM. */
    if (current_mode == MODE_MULTIMETER) {
        int8_t sk = softkey_slot_for_button(button);
        if (sk >= 0) {
            (void)meter_softkey_press(sk);
            cmd = DCMD_DRAW_METER;
            send_cmd(dq, cmd);
            /* Same settings hook as the end of this function: a softkey
             * changes saved state (function, view) like any other button. */
            uint32_t now = settings_now_ms();
            settings_store_note_change(now);
            (void)settings_store_service(now);
            return cmd;
        }
    }
    /* Same in the scope (softkey UI P2, 2026-12-15). Before this, the four
     * keys were MOVE = focus cycle, SELECT = probe, TRIGGER = cursors (U04:
     * "TRIGGER silently toggled cursors"), PRM = view, with nothing on the
     * screen saying so. */
    if (current_mode == MODE_OSCILLOSCOPE) {
        int8_t sk = softkey_slot_for_button(button);
        if (sk >= 0) {
            /* Auto-hide, bar hidden: this press only brings the bar up; the
             * display task sees that itself, without a full redraw. */
            if (!scope_bars_softkey(settings_now_ms()))
                return DCMD_NONE_MODAL_DROP;
            const bool menu_was = scope_menu_get() != SCOPE_MENU_MAIN;
            (void)scope_softkey_press(sk);
            scope_bars_after_key(menu_was, scope_menu_get() != SCOPE_MENU_MAIN, settings_now_ms());
            send_cmd(dq, cmd);              /* DCMD_REDRAW_ALL, as every scope key sent */
            uint32_t now = settings_now_ms();
            settings_store_note_change(now);
            (void)settings_store_service(now);
            return cmd;
        }
    }

    const bool scope_menu_was = scope_menu_get() != SCOPE_MENU_MAIN;

    switch (button) {

    /* -- Mode / Navigation ---------------------------------------- */

    /* MENU tapped cycles the instruments: scope -> meter -> signal
     * generator -> scope. In Settings it backs out of a sub-menu, then goes
     * back to the mode Settings was opened from. MENU held (BTN_MENU_HOLD,
     * 0.8 s, tap_hold.h) opens Settings from any mode, and in Settings goes
     * back. Until 2026-12-29 Settings was the fourth stop of the tap cycle
     * (#146: "I don't think it should be a place you go often"). */
    case BTN_MENU:
        if (current_mode == MODE_SETTINGS && settings_depth > 0) {
            meter_autoselect_cancel();
            settings_depth = 0;
            settings_sub_selected = 0;
        } else if (current_mode == MODE_SETTINGS) {
            input_enter_mode(settings_return);
        } else {
            input_enter_mode(current_mode == MODE_OSCILLOSCOPE ? MODE_MULTIMETER
                           : current_mode == MODE_MULTIMETER  ? MODE_SIGNAL_GEN
                           :                                    MODE_OSCILLOSCOPE);
        }
        /* Leaving a mode, or backing out of the settings menu, is a deliberate
         * boundary: commit now rather than waiting out the settle window. */
        (void)settings_store_flush(settings_now_ms());
        send_cmd(dq, cmd);
        break;

    case BTN_MENU_HOLD:
        input_enter_mode(current_mode == MODE_SETTINGS ? settings_return : MODE_SETTINGS);
        (void)settings_store_flush(settings_now_ms());
        send_cmd(dq, cmd);
        break;

    /* -- Channel buttons ------------------------------------------ */

    /* Off -> on + selected + its menu; on -> selected + its menu; pressed
     * again with its menu open -> off (U01: there was no way to turn a
     * channel off). Coupling moved into the menu: until 2026-12-15 CH1/CH2
     * cycled DC/AC directly. */
    case BTN_CH1:
        if (current_mode == MODE_OSCILLOSCOPE) {
            scope_channel_key(0, pb, sizeof(pb));
            fpga_apply_channel_routing();
            trig_source_follow_channels();
            popup_and_redraw(dq, pb);
        } else {
            send_cmd(dq, cmd);
        }
        break;

    case BTN_CH2:
        if (current_mode == MODE_OSCILLOSCOPE) {
            scope_channel_key(1, pb, sizeof(pb));
            fpga_apply_channel_routing();
            trig_source_follow_channels();
            popup_and_redraw(dq, pb);
        } else {
            send_cmd(dq, cmd);
        }
        break;

    /* -- Trigger -------------------------------------------------- */

    /* In the scope, TRIGGER and MOVE are softkeys (scope_softkey.c, caught
     * before this switch): TRIGGER opens the trigger menu, MOVE is "Arrows".
     * Other modes get a plain redraw. */
    case BTN_TRIGGER:
    case BTN_MOVE:
        send_cmd(dq, cmd);
        break;

    /* -- Save (screenshot) ---------------------------------------- */

    case BTN_SAVE:
#if defined(FPGA_BENCH_SAVE_PC12) && FPGA_BENCH_SAVE_PC12
        /* BENCH IMAGES ONLY (guest-warmtest*). Until 2026-10-03 this was gated
         * on FPGA_WARM_HANDOFF_TEST, which the release image (guest-coldtrace)
         * also defines -- so in v0.4.0 SAVE silently flipped CH1's input PATH
         * relay (PC12: direct vs ~30x attenuated, set per range by the range
         * table), leaving the volts/div calibration wrong until the next range
         * change. It now needs its own flag.
         *
         * Warm-handoff bench build: SAVE toggles the input-routing relay
         * PC12 for a live A/B. Bench run 4 (2026-08-12) showed the input
         * path connected but AC-coupled — finger noise passes, DC blocked —
         * and PC12 (driven LOW by our approximate range table) is the
         * suspected coupling/routing select. Pure GPIO relay write (Exp C:
         * signal relay, not a config strap); costs nothing to flip live. */
        if (current_mode == MODE_OSCILLOSCOPE) {
            if (GPIOC->odt & (1U << 12)) {
                GPIOC->clr = (1U << 12);
                scope_show_popup("PC12: LOW");
            } else {
                GPIOC->scr = (1U << 12);
                scope_show_popup("PC12: HIGH");
            }
            send_cmd(dq, cmd);
            break;
        }
#endif
#if defined(FPGA_PIN_SWEEP_BUILD) && FPGA_PIN_SWEEP_BUILD
        /* Bench build: SAVE runs the RECONFIG_N candidate pin sweep instead of
         * its normal action. Gated to a button and run from here — NOT from
         * fpga_init — so a bad pulse costs a power-cycle rather than a failed
         * boot; three failed boots latch the bootloader into SAFE MODE, which
         * this unit has already done twice. Re-runnable without a reflash. */
        if (current_mode == MODE_OSCILLOSCOPE) {
            scope_show_popup("PIN SWEEP...");
            fpga_reconfig_pin_sweep();
            send_cmd(dq, cmd);
            break;
        }
#endif
        if (current_mode == MODE_MULTIMETER) {
            meter_toggle_debug_overlay();
            send_cmd(dq, cmd);
        } else {
            /* There is no on-device screenshot store: src/util/screenshot.c has
             * no caller, and writing the stock FAT volume is not implemented.
             * Until 2026-10-03 this printed "SAVED #n" and wrote nothing
             * (audit P3, dev plan 2.6) -- a confirmation of something that
             * never happened. Say so instead. Screenshots work over USB:
             * scripts/screenshot.py (CRC-verified, needs a held screen). */
            scope_show_popup("SAVE: not in this build");
            send_cmd(dq, cmd);
        }
        break;

    /* -- Auto ----------------------------------------------------- */

    case BTN_AUTO:
        if (current_mode == MODE_MULTIMETER) {
            meter_autoselect_status_t st;
            meter_autoselect_get_status(&st);
            if (st.state == METER_AUTOSELECT_RUNNING) {
                meter_autoselect_cancel();
                scope_show_popup("AUTO CANCEL");
            } else if (meter_autoselect_start(700U)) {
                scope_show_popup("AUTO DMM");
            } else {
                scope_show_popup("AUTO ERR");
            }
            cmd = DCMD_DRAW_METER;
            send_cmd(dq, cmd);
        } else if (current_mode == MODE_OSCILLOSCOPE) {
#ifdef FEATURE_FFT
            if (scope_view != SCOPE_VIEW_TIME) {
                /* Auto-configure the spectrum view on what it actually
                 * analyses: the live CH1 record (head skipped, as the views
                 * do) when there is one, the demo signal only otherwise —
                 * and never in the live-capture builds, where the demo is
                 * compiled out (scope_ui.c fft_prepare_input). */
                int16_t *sbuf = fft_get_sample_buf();
                const volatile uint8_t *b = fpga_get_ch1_buf();
                if (sbuf && fpga_data_ready() && b != NULL) {
                    uint16_t n = fft_live_prepare((const uint8_t *)b,
                                                  FPGA_ADC_BUF_SIZE,
                                                  sbuf, FFT_SIZE);
                    fft_live_add_frac(sbuf, (const int8_t *)fpga_acq_frac(b), n);
                    if (n > 0)
                        fft_auto_configure(sbuf, n);
                }
#if !(defined(FPGA_WARM_HANDOFF_TEST) && FPGA_WARM_HANDOFF_TEST)
                else if (sbuf) {
                    test_signal_generate(TEST_SIG_SQUARE, sbuf,
                                         FFT_SIZE, fft_get_config()->sample_rate_hz,
                                         1000.0f, 0.0f, 0.8f);
                    fft_auto_configure(sbuf, FFT_SIZE);
                }
#endif
                send_cmd(dq, cmd);
                break;
            }
#endif
            /* Time view: kept free for Autoset (#68). It was the mask key
             * until 2026-12-21; the mask is Measure -> Mask. */
            popup_and_redraw(dq, "No Autoset yet");
        }
        break;

    /* -- PRM / SELECT --------------------------------------------- */

    /* In the scope, PRM and SELECT are softkeys (View, Measure); see the
     * dispatcher at the top of this function. */
    case BTN_PRM:
        if (current_mode == MODE_SIGNAL_GEN) {
            /* Cycle frequency presets: 1 -> 10 -> 100 -> 1k -> 10k -> 25k -> 1 Hz */
            const siggen_config_t *sc = siggen_get_config();
            float f = sc->frequency_hz;
            if (f < 10.0f) f = 10.0f;
            else if (f < 100.0f) f = 100.0f;
            else if (f < 1000.0f) f = 1000.0f;
            else if (f < 10000.0f) f = 10000.0f;
            else if (f < 25000.0f) f = 25000.0f;
            else f = 1.0f;
            siggen_set_frequency(f);
            /* DCMD_DRAW_SIGGEN, not the default DCMD_REDRAW_ALL: the
             * generator panel owns rows 16..223 and repaints them itself,
             * so a full-screen clear + status/info bar repaint on every
             * adjustment was pure flicker. The display task also gates
             * DCMD_DRAW_SIGGEN on the settings actually moving, which
             * REDRAW_ALL cannot be gated on (it is the hard invalidate —
             * see main.c). Applies to all seven siggen adjustments. */
            cmd = DCMD_DRAW_SIGGEN;
            send_cmd(dq, cmd);
        }
        break;

    case BTN_SELECT:
        if (current_mode == MODE_SIGNAL_GEN) {
            siggen_cycle_waveform();
            cmd = DCMD_DRAW_SIGGEN;
            send_cmd(dq, cmd);
        } else if (current_mode == MODE_SETTINGS &&
                   settings_depth == 5) {
            /* Resistor calc: simulate measurement */
            resistor_calc_simulate_measure();
            cmd = DCMD_DRAW_SETTINGS;
            send_cmd(dq, cmd);
        } else if (current_mode == MODE_SETTINGS &&
                   settings_depth == 4) {
            /* Component tester: cycle component type */
            comp_test_cycle_type();
            cmd = DCMD_DRAW_SETTINGS;
            send_cmd(dq, cmd);
        }
        break;

    /* -- UP / DOWN ------------------------------------------------ */

    case BTN_UP:
        if (current_mode == MODE_SETTINGS) {
            if (settings_depth == 5) {
                resistor_calc_change_color(1);
            } else if (settings_depth == 0) {
                if (settings_selected > 0) settings_selected--;
            } else if (settings_depth == 3) {
                if (settings_sub_selected > 0) settings_sub_selected--;
            } else if (settings_depth == 1) {
                if (settings_sub_selected > 0) settings_sub_selected--;
            }
            cmd = DCMD_DRAW_SETTINGS;
            send_cmd(dq, cmd);
        }
        /* Cursor movement in scope time view */
        else if (current_mode == MODE_OSCILLOSCOPE &&
                 ss->cursor.mode != CURSOR_OFF) {
            scope_cursor_move(-4);
            cmd = DCMD_DRAW_SCOPE;
            send_cmd(dq, cmd);
        }
#ifdef FEATURE_FFT
        else if (current_mode == MODE_OSCILLOSCOPE &&
                 scope_view != SCOPE_VIEW_TIME) {
            fft_adjust_ref_level(5.0f);
            send_cmd(dq, cmd);
        }
#endif
        else if (current_mode == MODE_OSCILLOSCOPE && mask_focus_active()) {
            mask_adjust_tol(+2, 0, pb, sizeof(pb));
            popup_and_redraw(dq, pb);
        }
        else if (current_mode == MODE_OSCILLOSCOPE && scope_trig_level_focus) {
            trig_level_key(+1, pb, sizeof(pb));
            popup_and_redraw(dq, pb);
        }
        else if (current_mode == MODE_OSCILLOSCOPE && scope_hpos_focus) {
            vpos_key(+1, pb, sizeof(pb));
            popup_and_redraw(dq, pb);
        }
        else if (current_mode == MODE_OSCILLOSCOPE) {
            channel_state_t *ch = (active_channel == 0) ? &ss->ch1 : &ss->ch2;
            scope_adjust_vdiv(ch, 1);
            /* Push it to the RELAYS. Before 2026-08-20 (EXP-19) this line did
             * not exist and the button only changed the label and the
             * counts->volts k while the frontend stayed at the boot range —
             * the decorative-timebase-button bug (EXP-17), on the axis where
             * it prints a confidently wrong VOLTAGE. */
            const bool vd_ok = fpga_apply_vdiv((uint8_t)(active_channel + 1),
                                               ch->vdiv_idx);
            /* Same derived label the status bar shows — see scope_cal.h.
             * Two different volts/div strings for one range would be worse
             * than the wrong one we replaced. */
            char vd[12];
            scope_cal_range_label((uint8_t)(active_channel + 1),
                                  ch->vdiv_idx, vd, sizeof(vd));
            snprintf(pb, sizeof(pb), vd_ok ? "CH%d %s/div" : "CH%d %s NOT SET",
                     active_channel + 1, vd);
            popup_and_redraw(dq, pb);
        }
        else if (current_mode == MODE_MULTIMETER &&
                 meter_layout == METER_LAYOUT_FUSE) {
            fuse_next_rating();   /* UP = larger */
            send_cmd(dq, cmd);
        }
        else if (current_mode == MODE_MULTIMETER &&
                 meter_layout == METER_LAYOUT_LIMITS) {
            meter_limits_nudge(+1);
            cmd = DCMD_DRAW_METER;
            send_cmd(dq, cmd);
        }
        else if (current_mode == MODE_SIGNAL_GEN) {
            siggen_amplitude_up();
            cmd = DCMD_DRAW_SIGGEN;
            send_cmd(dq, cmd);
        }
        break;

    case BTN_DOWN:
        if (current_mode == MODE_SETTINGS) {
            if (settings_depth == 5) {
                resistor_calc_change_color(-1);
            } else if (settings_depth == 0) {
                if (settings_selected < SETTINGS_ITEM_COUNT - 1)
                    settings_selected++;
            } else if (settings_depth == 3) {
                /* Math/persist sub-menu: 3 items (0,1,2) */
                if (settings_sub_selected < 2) settings_sub_selected++;
            } else if (settings_depth == 1) {
                if (settings_sub_selected < SETTINGS_OSC_ITEM_COUNT - 1)
                    settings_sub_selected++;
            }
            cmd = DCMD_DRAW_SETTINGS;
            send_cmd(dq, cmd);
        }
        /* Cursor movement */
        else if (current_mode == MODE_OSCILLOSCOPE &&
                 ss->cursor.mode != CURSOR_OFF) {
            scope_cursor_move(4);
            cmd = DCMD_DRAW_SCOPE;
            send_cmd(dq, cmd);
        }
#ifdef FEATURE_FFT
        else if (current_mode == MODE_OSCILLOSCOPE &&
                 scope_view != SCOPE_VIEW_TIME) {
            fft_adjust_ref_level(-5.0f);
            send_cmd(dq, cmd);
        }
#endif
        else if (current_mode == MODE_OSCILLOSCOPE && mask_focus_active()) {
            mask_adjust_tol(-2, 0, pb, sizeof(pb));
            popup_and_redraw(dq, pb);
        }
        else if (current_mode == MODE_OSCILLOSCOPE && scope_trig_level_focus) {
            trig_level_key(-1, pb, sizeof(pb));
            popup_and_redraw(dq, pb);
        }
        else if (current_mode == MODE_OSCILLOSCOPE && scope_hpos_focus) {
            vpos_key(-1, pb, sizeof(pb));
            popup_and_redraw(dq, pb);
        }
        else if (current_mode == MODE_OSCILLOSCOPE) {
            channel_state_t *ch = (active_channel == 0) ? &ss->ch1 : &ss->ch2;
            scope_adjust_vdiv(ch, -1);
            /* Push it to the RELAYS. Before 2026-08-20 (EXP-19) this line did
             * not exist and the button only changed the label and the
             * counts->volts k while the frontend stayed at the boot range —
             * the decorative-timebase-button bug (EXP-17), on the axis where
             * it prints a confidently wrong VOLTAGE. */
            const bool vd_ok = fpga_apply_vdiv((uint8_t)(active_channel + 1),
                                               ch->vdiv_idx);
            /* Same derived label the status bar shows — see scope_cal.h.
             * Two different volts/div strings for one range would be worse
             * than the wrong one we replaced. */
            char vd[12];
            scope_cal_range_label((uint8_t)(active_channel + 1),
                                  ch->vdiv_idx, vd, sizeof(vd));
            snprintf(pb, sizeof(pb), vd_ok ? "CH%d %s/div" : "CH%d %s NOT SET",
                     active_channel + 1, vd);
            popup_and_redraw(dq, pb);
        }
        else if (current_mode == MODE_MULTIMETER &&
                 meter_layout == METER_LAYOUT_FUSE) {
            fuse_prev_rating();
            send_cmd(dq, cmd);
        }
        else if (current_mode == MODE_MULTIMETER &&
                 meter_layout == METER_LAYOUT_LIMITS) {
            meter_limits_nudge(-1);
            cmd = DCMD_DRAW_METER;
            send_cmd(dq, cmd);
        }
        else if (current_mode == MODE_SIGNAL_GEN) {
            siggen_amplitude_down();
            cmd = DCMD_DRAW_SIGGEN;
            send_cmd(dq, cmd);
        }
        break;

    /* -- LEFT / RIGHT --------------------------------------------- */

    case BTN_LEFT:
        if (current_mode == MODE_SETTINGS && settings_depth == 0 &&
            (settings_selected == 2 || settings_selected == 3 ||
             settings_selected == 7)) {
            if (settings_selected == 2)
                auto_off_step(-1);
            else if (settings_selected == 3)
                theme_cycle_reverse();
            else
                startup_mode_adjust(-1);
            cmd = DCMD_DRAW_SETTINGS;
            send_cmd(dq, cmd);
        }
        else if (current_mode == MODE_SETTINGS && settings_depth == 1) {
            osc_settings_adjust(-1);
            cmd = DCMD_DRAW_SETTINGS;
            send_cmd(dq, cmd);
        }
        else if (current_mode == MODE_SETTINGS && settings_depth == 5) {
            resistor_calc_move_band(-1);
            cmd = DCMD_DRAW_SETTINGS;
            send_cmd(dq, cmd);
        }
        /* Cursor: switch active cursor */
        else if (current_mode == MODE_OSCILLOSCOPE &&
            ss->cursor.mode != CURSOR_OFF) {
            scope_cursor_next_sel();
            cmd = DCMD_DRAW_SCOPE;
            send_cmd(dq, cmd);
        }
        /* Meter: fuse type or previous sub-mode */
        else if (current_mode == MODE_MULTIMETER) {
            if (meter_layout == METER_LAYOUT_FUSE) {
                fuse_prev_type();
            } else {
                meter_function_step(-1);
            }
            send_cmd(dq, cmd);
        }
#ifdef FEATURE_FFT
        else if (current_mode == MODE_OSCILLOSCOPE &&
            scope_view != SCOPE_VIEW_TIME) {
            fft_zoom_in();
            send_cmd(dq, cmd);
        }
#endif
        else if (current_mode == MODE_SIGNAL_GEN) {
            siggen_duty_cycle_down();
            cmd = DCMD_DRAW_SIGGEN;
            send_cmd(dq, cmd);
        }
        else if (current_mode == MODE_OSCILLOSCOPE && mask_focus_active()) {
            mask_adjust_tol(0, -1, pb, sizeof(pb));
            popup_and_redraw(dq, pb);
        }
        else if (current_mode == MODE_OSCILLOSCOPE && scope_hpos_focus) {
            trig_position_move(-1, pb, sizeof(pb));
            popup_and_redraw(dq, pb);
        }
        else if (current_mode == MODE_OSCILLOSCOPE) {
            scope_adjust_timebase(ss, -1);
            /* Push it to the FPGA. Before 2026-08-19 this line did not exist
             * and the button only relabelled the axis while the hardware kept
             * sampling at whatever the arm block left in reg 0x01 — so the
             * derived s/div below was a confident, wrong number. If the write
             * fails the rate did NOT change, so say so rather than print a
             * label for a rate that is not in force. */
            const bool tb_ok = fpga_apply_timebase(ss->timebase_idx);
            char tb[12];
            scope_timebase_label(ss->timebase_idx, tb, sizeof(tb));
            /* Short on purpose: pb is 24 bytes and a truncated warning is
             * worse than a terse one. */
            snprintf(pb, sizeof(pb), tb_ok ? "H=%s/div" : "H=%s NOT SET", tb);
            popup_and_redraw(dq, pb);
        }
        break;

    case BTN_RIGHT:
        if (current_mode == MODE_SETTINGS && settings_depth == 0 &&
            (settings_selected == 2 || settings_selected == 3 ||
             settings_selected == 7)) {
            if (settings_selected == 2)
                auto_off_step(1);
            else if (settings_selected == 3)
                theme_cycle();
            else
                startup_mode_adjust(1);
            cmd = DCMD_DRAW_SETTINGS;
            send_cmd(dq, cmd);
        }
        else if (current_mode == MODE_SETTINGS && settings_depth == 1) {
            osc_settings_adjust(+1);
            cmd = DCMD_DRAW_SETTINGS;
            send_cmd(dq, cmd);
        }
        else if (current_mode == MODE_SETTINGS && settings_depth == 5) {
            resistor_calc_move_band(1);
            cmd = DCMD_DRAW_SETTINGS;
            send_cmd(dq, cmd);
        }
        /* Cursor: switch active cursor */
        else if (current_mode == MODE_OSCILLOSCOPE &&
            ss->cursor.mode != CURSOR_OFF) {
            scope_cursor_next_sel();
            cmd = DCMD_DRAW_SCOPE;
            send_cmd(dq, cmd);
        }
        /* Meter: fuse type or next sub-mode */
        else if (current_mode == MODE_MULTIMETER) {
            if (meter_layout == METER_LAYOUT_FUSE) {
                fuse_next_type();
            } else {
                meter_function_step(+1);
            }
            send_cmd(dq, cmd);
        }
#ifdef FEATURE_FFT
        else if (current_mode == MODE_OSCILLOSCOPE &&
            scope_view != SCOPE_VIEW_TIME) {
            fft_zoom_out();
            send_cmd(dq, cmd);
        }
#endif
        else if (current_mode == MODE_SIGNAL_GEN) {
            siggen_duty_cycle_up();
            cmd = DCMD_DRAW_SIGGEN;
            send_cmd(dq, cmd);
        }
        else if (current_mode == MODE_OSCILLOSCOPE && mask_focus_active()) {
            mask_adjust_tol(0, +1, pb, sizeof(pb));
            popup_and_redraw(dq, pb);
        }
        else if (current_mode == MODE_OSCILLOSCOPE && scope_hpos_focus) {
            trig_position_move(+1, pb, sizeof(pb));
            popup_and_redraw(dq, pb);
        }
        else if (current_mode == MODE_OSCILLOSCOPE) {
            scope_adjust_timebase(ss, 1);
            /* Push it to the FPGA. Before 2026-08-19 this line did not exist
             * and the button only relabelled the axis while the hardware kept
             * sampling at whatever the arm block left in reg 0x01 — so the
             * derived s/div below was a confident, wrong number. If the write
             * fails the rate did NOT change, so say so rather than print a
             * label for a rate that is not in force. */
            const bool tb_ok = fpga_apply_timebase(ss->timebase_idx);
            char tb[12];
            scope_timebase_label(ss->timebase_idx, tb, sizeof(tb));
            /* Short on purpose: pb is 24 bytes and a truncated warning is
             * worse than a terse one. */
            snprintf(pb, sizeof(pb), tb_ok ? "H=%s/div" : "H=%s NOT SET", tb);
            popup_and_redraw(dq, pb);
        }
        break;

    /* -- OK ------------------------------------------------------- */

    case BTN_OK:
        if (current_mode == MODE_SETTINGS) {
            input_handle_settings_ok();
            send_cmd(dq, cmd);
        } else if (current_mode == MODE_SIGNAL_GEN) {
            const siggen_config_t *sc = siggen_get_config();
            siggen_enable(!sc->output_enabled);
            cmd = DCMD_DRAW_SIGGEN;
            send_cmd(dq, cmd);
        } else if (current_mode == MODE_MULTIMETER) {
            /* OK = Hold (softkey UI): freeze the reading on screen now. */
            meter_hold_toggle_now();
            cmd = DCMD_DRAW_METER;
            send_cmd(dq, cmd);
        } else if (current_mode == MODE_OSCILLOSCOPE) {
            if (scope_mask_hold_active()) {
                /* A mask failure is being held (stop-on-fail): OK resumes
                 * testing rather than toggling RUN/STOP, which would leave
                 * the acquisition frozen behind a STOP the user never set. */
                (void)scope_mask_post(SCOPE_MASK_REQ_RELEASE, 0, 0, 0);
                scope_show_popup("MASK: RESUME");
            } else if (ss->running && ss->trigger.mode == TRIG_SINGLE &&
                       fpga_acq_trigger_state() == FPGA_TRIG_ST_DONE) {
                /* SINGLE has its record: OK takes another, as on most
                 * scopes (F32: until 2026-12-16 only re-selecting the mode
                 * re-armed it). A second OK while armed is STOP, below. */
                fpga_acq_single_rearm();
                scope_show_popup("SINGLE: armed");
            } else {
                scope_toggle_running(ss);
                /* RUN into SINGLE is a fresh shot, not the old record. */
                if (ss->running && ss->trigger.mode == TRIG_SINGLE)
                    fpga_acq_single_rearm();
                scope_show_popup(ss->running ? "RUN" : "STOP");
            }
            send_cmd(dq, cmd);
        }
        break;

    /* -- Power ---------------------------------------------------- */

    case BTN_POWER:
        {
            const theme_t *th = theme_get();
            uint16_t bg = 0x0010;  /* dark background */

            /* MENU + POWER → clean handoff to the factory IAP bootloader.
             * The FNIRSI bootloader at 0x08000000 checks the MENU key at
             * reset; the user is holding it, so a plain reset (NOT the DFU
             * magic-word path — that was for our retired HID bootloader)
             * lands in stock upgrade mode. Replaces the old behavior where
             * POWER alone hit the shutdown countdown and MENU+POWER froze.
             * The bootloader draws its own "firmware upgrade" screen, so no
             * delay/message here — reset immediately while MENU is still down. */
            if (button_scan_get_raw() & BTN_SCAN_MENU_MASK) {
                /* Reboot boundary — same reasoning as the DFU entry above. */
                (void)settings_store_flush(settings_now_ms());
                __DSB();
                NVIC_SystemReset();
                while (1) { }
            }

            /* Claim the screen. The display task keeps repainting live modes
             * every 50 ms tick, so an overlay drawn inline from this task was
             * overdrawn within one frame in scope mode ("flashing countdown",
             * 2026-08-20). ui_modal_active makes the display task drop all
             * rendering; the short delay lets a frame already in flight
             * finish before we paint over it. */
            ui_modal_active = true;
            vTaskDelay(pdMS_TO_TICKS(120));

            /* Countdown 3..2..1 while POWER button held. The full overlay is
             * repainted each second (cheap: one rect + two strings) so even a
             * frame that slipped past the modal claim heals within 1 s. */
            for (int countdown = 3; countdown > 0; countdown--) {
                char digit[2] = { '0' + countdown, '\0' };
                lcd_fill_rect(60, 80, 200, 80, bg);
                font_draw_string_center(160, 88, "Hold to power off",
                                        th->warning, bg, &font_medium);
                font_draw_string_center(160, 115, digit,
                                        th->text_primary, bg, &font_large);

                /* Wait 1 second, polling button every 50ms */
                for (int i = 0; i < 20; i++) {
                    vTaskDelay(pdMS_TO_TICKS(50));
                    /* PC8 active LOW — if released, cancel */
                    if (GPIOC->idt & (1U << 8)) {
                        /* Button released — cancel, hand the screen back */
                        ui_modal_active = false;
                        send_cmd(dq, DCMD_REDRAW_ALL);
                        goto power_done;
                    }
                }
            }

            /* Still held after 3 seconds — power off */
            input_power_off();
        }
        power_done:
        break;

    default:
        break;
    }

    /* Any scope key keeps the softkey bar up; CH1/CH2 open a menu, which
     * brings it up (scope_layout.h). */
    if (current_mode == MODE_OSCILLOSCOPE && button != BTN_MENU && button != BTN_MENU_HOLD)
        scope_bars_after_key(scope_menu_was, scope_menu_get() != SCOPE_MENU_MAIN, settings_now_ms());

    /* Settings persistence, once per button, after the handler has had its
     * effect. note_change() is a struct compare — no flash access at all when
     * nothing changed, which is the overwhelming majority of presses.
     * service() writes only once a change has been quiet for the settle
     * window, so holding an arrow key through ten values costs one record. */
    {
        uint32_t now = settings_now_ms();
        settings_store_note_change(now);
        (void)settings_store_service(now);
    }

    return cmd;
}
