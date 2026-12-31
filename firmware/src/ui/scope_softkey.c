/*
 * Scope softkeys -- see scope_softkey.h and docs/specs/platform/softkey-ui.md.
 */
#include "scope_softkey.h"
#include "scope_state.h"
#include "scope_mask.h"
#include "ui.h"
#include "scope_strip.h"
#include <stdio.h>

/* One byte of static RAM: which menu replaces the main bar. */
static uint8_t g_menu = SCOPE_MENU_MAIN;

scope_menu_t scope_menu_get(void) { return (scope_menu_t)g_menu; }

static void arrows_to_vdiv(void)
{
    scope_trig_level_focus = false;
    scope_hpos_focus = false;
    scope_mask_focus = false;
}

void scope_menu_reset(void)
{
    if (g_menu == SCOPE_MENU_TRIGGER)
        scope_trig_level_focus = false;     /* the menu lent the arrows to the level */
    g_menu = SCOPE_MENU_MAIN;
}

void scope_softkeys_timeout(void)
{
    /* The bar hides and its menu closes, but the arrows keep what they
     * adjust; the top bar's tag (scope_arrows_tag) says what that is. Until
     * 2026-12-30 they went back to V/div here, with nothing on screen to say
     * so: with Arrows on Position, a 5 s pause turned UP/DOWN into V/div
     * (#202 bench, unit #1). A trigger menu that lent the arrows to the
     * level keeps lending them; Back, a channel key or Arrows takes them. */
    g_menu = SCOPE_MENU_MAIN;
}

const char *scope_arrows_tag(uint8_t *ch)
{
    const scope_state_t *ss = scope_state_get();
    uint8_t c = active_channel ? 1u : 0u;
    const char *t = NULL;
    if (ss->cursor.mode != CURSOR_OFF)                               t = "Cur";
    else if (scope_mask_focus && scope_mask_state() != MASK_PF_EMPTY) t = "Tol";
    else if (scope_trig_level_focus)                                 t = "Lvl";
    else if (scope_hpos_focus)                                       t = "Pos";
    if (ch) *ch = c;
    return t;
}

static void open_menu(scope_menu_t m)
{
    if (g_menu == SCOPE_MENU_TRIGGER && m != SCOPE_MENU_TRIGGER)
        scope_trig_level_focus = false;
    g_menu = (uint8_t)m;
    if (m == SCOPE_MENU_TRIGGER) {
        /* Rigol's convention: inside the trigger menu the knob is the level. */
        arrows_to_vdiv();
        scope_trig_level_focus = true;
    } else if (m == SCOPE_MENU_CHANNEL) {
        arrows_to_vdiv();                   /* arrows set the selected channel's V/div */
    }
}

static channel_state_t *active_ch(void)
{
    scope_state_t *ss = scope_state_get();
    return (active_channel == 0) ? &ss->ch1 : &ss->ch2;
}

static bool time_view(void) { return scope_view == SCOPE_VIEW_TIME; }

/* ── value text ─────────────────────────────────────────────────── */

static const char *const cursor_names[CURSOR_MODE_COUNT] = { "Off", "Time", "Volt", "Both" };

/* What the arrows own right now -- in the order the arrow handlers in
 * input_handler.c test it, so the label cannot claim a control the arrows
 * do not have (cursors first, then the mask, then the level, then position). */
static void skv_arrows(char *b, uint8_t n)
{
    const scope_state_t *ss = scope_state_get();
    const char *t = "V/div";
    if (ss->cursor.mode != CURSOR_OFF)                          t = "Cursors";
    else if (scope_mask_focus && scope_mask_state() != MASK_PF_EMPTY) t = "Mask tol";
    else if (scope_trig_level_focus)                            t = "Trig lvl";
    else if (scope_hpos_focus)                                  t = "Position";
    snprintf(b, n, "%s", t);
}
static bool ska_arrows(void)
{
    char v[SOFTKEY_VALUE_MAX];
    skv_arrows(v, sizeof v);
    return v[0] != 'V';                     /* highlighted while not the default */
}

static void skv_measure(char *b, uint8_t n)
{
    mask_pf_state_t st = scope_mask_state();
    const char *t = (st == MASK_PF_TEACHING) ? "Teach"
                  : (st != MASK_PF_EMPTY)    ? "Mask"
                  : (scope_state_get()->cursor.mode != CURSOR_OFF) ? "Cursor" : "Pick";
    snprintf(b, n, "%s >", t);
}
static bool ska_measure(void)
{
    return scope_mask_state() != MASK_PF_EMPTY ||
           scope_state_get()->cursor.mode != CURSOR_OFF;
}

static void skv_trigger(char *b, uint8_t n)
{
    snprintf(b, n, "%s >", trigger_mode_labels[scope_state_get()->trigger.mode]);
}

static void skv_view(char *b, uint8_t n)
{
    static const char *const names[SCOPE_VIEW_COUNT] = { "Time", "FFT", "Split", "Waterfall", "X-Y" };
    snprintf(b, n, "%s", (scope_view < SCOPE_VIEW_COUNT) ? names[scope_view] : "?");
}

static void skv_back(char *b, uint8_t n) { snprintf(b, n, "< Back"); }
static void skp_back(void) { scope_menu_reset(); }

static void skv_trig_mode(char *b, uint8_t n)
{
    snprintf(b, n, "%s", trigger_mode_labels[scope_state_get()->trigger.mode]);
}
/* Source and edge on one key (slice 2, 2026-12-16): four keys, and the
 * rightmost must stay "< Back". */
static void skv_trig_slope(char *b, uint8_t n)
{
    const scope_state_t *ss = scope_state_get();
    snprintf(b, n, "CH%c %c", ss->trigger.source == TRIG_SRC_CH2 ? '2' : '1',
             ss->trigger.edge == TRIG_RISING ? '^' : 'v');
}
/* The code in force on the wire (reg 0x08), not a recomputation from the
 * level: the inert-controls lesson. */
static void skv_trig_level(char *b, uint8_t n)
{
    scope_fmt_trig_level(b, n, NULL, scope_key_trig_q4(), scope_key_trig_zero_q4(),
                         scope_key_trig_v_per_count());
}
/* Lit only while the arrows really set the level: the time view, no cursors
 * (cursors take the arrows first). */
static bool ska_trig_level(void)
{
    return time_view() && scope_trig_level_focus &&
           scope_state_get()->cursor.mode == CURSOR_OFF;
}

static void skv_cursors(char *b, uint8_t n)
{
    uint8_t m = (uint8_t)scope_state_get()->cursor.mode;
    snprintf(b, n, "%s", (m < CURSOR_MODE_COUNT) ? cursor_names[m] : "?");
}
static bool ska_cursors(void) { return scope_state_get()->cursor.mode != CURSOR_OFF; }

/* Off -> Teach -> Stop (testing, stop on a fail; where a teach starts) ->
 * On (testing, keep going) -> Off. Stop-on-fail had its own key until slice
 * 2 (2026-12-16), which kept the Measure menu's keys moving: it appeared
 * only while a mask existed. */
static void skv_mask(char *b, uint8_t n)
{
    mask_pf_state_t st = scope_mask_state();
    scope_mask_summary_t m;
    scope_mask_summary(&m);
    snprintf(b, n, "%s", st == MASK_PF_EMPTY ? "Off" : st == MASK_PF_TEACHING ? "Teach"
                       : m.stop_on_fail ? "Stop" : "On");
}

static void skv_readout(char *b, uint8_t n)
{
    snprintf(b, n, "%s", scope_strip_preset_name(scope_strip_preset_get()));
}

static void skv_coupling(char *b, uint8_t n) { snprintf(b, n, "%s", coupling_labels[active_ch()->coupling]); }
static void skv_probe(char *b, uint8_t n)    { snprintf(b, n, "%s", probe_labels[active_ch()->probe]); }

/* Value = the setting; lit = the FPGA is really doing it (the two differ for
 * as long as the scope is paused). One setting for both channels. */
static void skv_acquire(char *b, uint8_t n)
{
    static const char *const name[] = { "Normal", "Peak", "Average" };
    const uint8_t m = scope_key_acq_mode();
    snprintf(b, n, "%s", m < 3u ? name[m] : "?");
}
static bool ska_acquire(void) { return scope_key_acq_active() != 0u; }

#ifdef FEATURE_FFT
static void skv_window(char *b, uint8_t n)
{
    static const char *const names[] = { "Rect", "Hann", "Hamm", "BHar", "Flat" };
    const fft_config_t *cfg = fft_get_config();
    unsigned w = cfg ? (unsigned)cfg->window : 0u;
    snprintf(b, n, "%s", (w < sizeof names / sizeof names[0]) ? names[w] : "?");
}
#endif

/* ── presses that only move between menus ───────────────────────── */

static void skp_measure(void) { open_menu(SCOPE_MENU_MEASURE); }
static void skp_trigger(void) { open_menu(SCOPE_MENU_TRIGGER); }

/* ── the tables ─────────────────────────────────────────────────── */

#ifdef FEATURE_FFT
#define VIEW_KEY  { "View", skv_view, scope_key_view, NULL }
#else
#define VIEW_KEY  { NULL, NULL, NULL, NULL }   /* one view only: no key */
#endif
#define BACK_KEY  { "Menu", skv_back, skp_back, NULL }

static const softkey_bar_t bar_main = {{
    { "Arrows",  skv_arrows,  scope_key_arrows, ska_arrows },
    { "Measure", skv_measure, skp_measure,      ska_measure },
    { "Trigger", skv_trigger, skp_trigger,      NULL },
    VIEW_KEY,
}};

#ifdef FEATURE_FFT
/* FFT, Split and Waterfall: the arrows set reference level and zoom there
 * (input_handler.c), so there is no Arrows key to offer; cursors and the
 * mask are time-view tools. */
static const softkey_bar_t bar_fft = {{
    { NULL, NULL, NULL, NULL },
    { "Window",  skv_window,  scope_key_fft_window, NULL },
    { "Trigger", skv_trigger, skp_trigger,          NULL },
    VIEW_KEY,
}};
#endif

/* X-Y: no time axis, no cursors or mask on it. */
static const softkey_bar_t bar_xy = {{
    { NULL, NULL, NULL, NULL },
    { NULL, NULL, NULL, NULL },
    { "Trigger", skv_trigger, skp_trigger, NULL },
    VIEW_KEY,
}};

static const softkey_bar_t bar_trigger = {{
    { "Mode",  skv_trig_mode,  scope_key_trig_mode, NULL },
    { "Slope", skv_trig_slope, scope_key_trig_slope, NULL },
    { "Level", skv_trig_level, scope_key_trig_50,   ska_trig_level },
    BACK_KEY,
}};

static const softkey_bar_t bar_measure = {{
    { "Cursors", skv_cursors, scope_key_cursors, ska_cursors },
    { "Mask",    skv_mask,    scope_key_mask,    NULL },
    { "Readout", skv_readout, scope_key_readout, NULL },
    BACK_KEY,
}};

static const softkey_bar_t bar_ch1 = {{
    { "CH1 Coupling", skv_coupling, scope_key_coupling, NULL },
    { "Probe",        skv_probe,    scope_key_probe,    NULL },
    { NULL, NULL, NULL, NULL },
    BACK_KEY,
}};

static const softkey_bar_t bar_ch2 = {{
    { "CH2 Coupling", skv_coupling, scope_key_coupling, NULL },
    { "Probe",        skv_probe,    scope_key_probe,    NULL },
    { NULL, NULL, NULL, NULL },
    BACK_KEY,
}};

/* With our own FPGA bitstream, in the time view: the third key is Acquire. */
static const softkey_bar_t bar_ch1_acq = {{
    { "CH1 Coupling", skv_coupling, scope_key_coupling, NULL },
    { "Probe",        skv_probe,    scope_key_probe,    NULL },
    { "Acquire",      skv_acquire,  scope_key_acquire,  ska_acquire },
    BACK_KEY,
}};

static const softkey_bar_t bar_ch2_acq = {{
    { "CH2 Coupling", skv_coupling, scope_key_coupling, NULL },
    { "Probe",        skv_probe,    scope_key_probe,    NULL },
    { "Acquire",      skv_acquire,  scope_key_acquire,  ska_acquire },
    BACK_KEY,
}};

const softkey_bar_t *const *scope_softkey_all_bars(void)
{
    static const softkey_bar_t *const all[] = {
        &bar_main,
#ifdef FEATURE_FFT
        &bar_fft,
#endif
        &bar_xy, &bar_trigger, &bar_measure,
        &bar_ch1, &bar_ch2, &bar_ch1_acq, &bar_ch2_acq, NULL
    };
    return all;
}

const softkey_bar_t *scope_softkey_bar(void)
{
    switch (g_menu) {
    case SCOPE_MENU_TRIGGER: return &bar_trigger;
    case SCOPE_MENU_MEASURE:
        return &bar_measure;
    case SCOPE_MENU_CHANNEL:
        if (scope_key_acq_supported() && time_view())
            return (active_channel == 0) ? &bar_ch1_acq : &bar_ch2_acq;
        return (active_channel == 0) ? &bar_ch1 : &bar_ch2;
    default: break;
    }
    if (scope_view == SCOPE_VIEW_XY) return &bar_xy;
#ifdef FEATURE_FFT
    if (!time_view()) return &bar_fft;
#endif
    return &bar_main;
}

bool scope_softkey_press(int8_t slot)
{
    /* The Measure menu is a time-view menu; a view change elsewhere (the
     * shell's `view`) must not leave it open over an FFT. */
    if (g_menu == SCOPE_MENU_MEASURE && !time_view())
        scope_menu_reset();
    return softkey_bar_press(scope_softkey_bar(), slot);
}

void scope_softkeys_draw(void) { softkey_bar_draw(scope_softkey_bar()); }

uint32_t scope_softkeys_epoch(void)
{
    return softkey_bar_epoch(scope_softkey_bar()) ^ ((uint32_t)g_menu << 28);
}

/* ── CH1 / CH2 ──────────────────────────────────────────────────── */

void scope_channel_key(uint8_t ch, char *pb, size_t n)
{
    scope_state_t *ss = scope_state_get();
    channel_state_t *c = ch ? &ss->ch2 : &ss->ch1;
    channel_state_t *o = ch ? &ss->ch1 : &ss->ch2;

    if (!c->enabled) {
        c->enabled = true;
        active_channel = ch;
        open_menu(SCOPE_MENU_CHANNEL);
        snprintf(pb, n, "CH%u on", (unsigned)ch + 1u);
    } else if (g_menu == SCOPE_MENU_CHANNEL && active_channel == ch) {
        c->enabled = false;
        scope_menu_reset();
        if (o->enabled) active_channel = (uint8_t)(1u - ch);
        snprintf(pb, n, "CH%u off", (unsigned)ch + 1u);
    } else {
        active_channel = ch;
        open_menu(SCOPE_MENU_CHANNEL);
        snprintf(pb, n, "CH%u selected", (unsigned)ch + 1u);
    }
}
