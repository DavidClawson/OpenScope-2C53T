/*
 * Scope softkeys (softkey UI P2) -- the label-has-a-handler rule, enforced.
 *
 * docs/specs/platform/softkey-ui.md S3: "every softkey label in every table
 * has a handler, and every handler changes state (no label-only keys: the
 * inert-controls lesson)". This links the real tables (scope_softkey.c), the
 * real bar component (softkey.c), the real scope state and the real fonts,
 * and replaces only the actions that touch hardware with stubs that count.
 *
 * Checked, over every bar scope_softkey.c can show:
 *   1. softkey_bar_valid(): no label without a handler, no hidden control.
 *   2. Every labelled key does something: an action runs or the menu moves.
 *   3. Every submenu's rightmost key is "< Back" and returns to the main bar.
 *   4. Every label and every value the key can show fits its cell in the
 *      font the bar draws it in (the cell is 80 px; 4 px are padding).
 *   5. CH1/CH2: off -> on + menu; on -> menu; again -> off.
 *   6. The trigger menu lends the arrows to the level and Back takes them
 *      back; a channel menu gives them to V/div.
 *   7. Bar selection follows the view, and the Measure menu cannot stay open
 *      over an FFT view.
 * Negative control: a bar with a label and no handler must be rejected, and
 * a key whose press changes nothing must be caught by check 2's detector.
 */
#include "scope_softkey.h"
#include "scope_state.h"
#include "scope_mask.h"
#include "scope_strip.h"
#include "ui.h"
#include "font.h"
#include "theme.h"
#include <stdio.h>
#include <string.h>

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ── the firmware globals this module reads ────────────────────────── */
volatile scope_view_t scope_view = SCOPE_VIEW_TIME;
volatile uint8_t      active_channel = 0;
volatile bool         scope_trig_level_focus, scope_hpos_focus, scope_mask_focus;

/* ── LCD stubs (softkey.c and font.c draw; nothing is checked here) ── */
void lcd_set_pixel(uint16_t x, uint16_t y, uint16_t c) { (void)x; (void)y; (void)c; }
void lcd_set_window(uint16_t x, uint16_t y, uint16_t w, uint16_t h) { (void)x; (void)y; (void)w; (void)h; }
void lcd_write_data(uint16_t d) { (void)d; }
void lcd_blit_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t *p) { (void)x; (void)y; (void)w; (void)h; (void)p; }
void lcd_fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t c) { (void)x; (void)y; (void)w; (void)h; (void)c; }

/* ── the mask, as the module sees it ─────────────────────────────── */
static mask_pf_state_t g_mask = MASK_PF_EMPTY;
static bool g_stop;
mask_pf_state_t scope_mask_state(void) { return g_mask; }
void scope_mask_summary(scope_mask_summary_t *m) { memset(m, 0, sizeof *m); m->state = g_mask; m->stop_on_fail = g_stop; }

static fft_config_t g_fft;
const fft_config_t *fft_get_config(void) { return &g_fft; }

/* ── action stubs: each counts, and mutates what the real one mutates ── */
static unsigned actions;
void scope_key_arrows(void)    { actions++; scope_trig_level_focus = !scope_trig_level_focus; }
void scope_key_coupling(void)  { actions++; channel_state_t *c = active_channel ? &scope_state_get()->ch2 : &scope_state_get()->ch1;
                                 c->coupling = (c->coupling == COUPLING_DC) ? COUPLING_AC : COUPLING_DC; }
void scope_key_probe(void)     { actions++; scope_cycle_probe(active_channel ? &scope_state_get()->ch2 : &scope_state_get()->ch1); }
static uint8_t g_acq; static bool g_acq_ok = true;
bool scope_key_acq_supported(void) { return g_acq_ok; }
uint8_t scope_key_acq_mode(void)   { return g_acq; }
uint8_t scope_key_acq_active(void) { return g_acq; }
void scope_key_acquire(void)   { actions++; g_acq = (uint8_t)((g_acq + 1u) % 3u); }
void scope_key_trig_mode(void) { actions++; scope_cycle_trigger_mode(scope_state_get()); }
void scope_key_trig_slope(void){ actions++; scope_cycle_trigger_edge(scope_state_get()); }
void scope_key_trig_50(void)   { actions++; }
void scope_key_cursors(void)   { actions++; scope_cursor_cycle_mode(); }
/* The real Mask key (input_handler.c): Off -> Teach (stop := on) -> Stop
 * -> On -> Off. */
void scope_key_mask(void)
{
    actions++;
    if (g_mask == MASK_PF_EMPTY)         { g_mask = MASK_PF_TEACHING; g_stop = true; }
    else if (g_mask == MASK_PF_TEACHING) { g_mask = MASK_PF_EMPTY; }
    else if (g_stop)                     { g_stop = false; }
    else                                 { g_mask = MASK_PF_EMPTY; }
}
void scope_key_readout(void)   { actions++; scope_strip_preset_cycle(); }
void scope_key_view(void)      { actions++; scope_view = (scope_view_t)((scope_view + 1) % SCOPE_VIEW_COUNT); }
void scope_key_fft_window(void){ actions++; g_fft.window = (fft_window_t)((g_fft.window + 1) % FFT_WINDOW_COUNT); }
static int32_t g_trig_q4 = 254 * 16;   /* the widest code text */
static float   g_trig_vpc = 0.0f;       /* 0 = no gain: the code */
static int32_t g_trig_zero = 156 * 16;  /* 0 V; vertical position moves it */
int32_t scope_key_trig_q4(void) { return g_trig_q4; }
int32_t scope_key_trig_zero_q4(void) { return g_trig_zero; }
float   scope_key_trig_v_per_count(void) { return g_trig_vpc; }

/* ── helpers ──────────────────────────────────────────────────────── */
#define CELL_TEXT_W  (SOFTKEY_CELL_W - 1 - 4)       /* cell, minus divider and left padding */

static void check_fits(const softkey_bar_t *bar, const char *where)
{
    for (int i = 0; i < SOFTKEY_N; i++) {
        const softkey_t *k = &bar->key[i];
        if (!k->label) continue;
        uint16_t lw = font_string_width(k->label, &font_small);
        CHECK(lw <= CELL_TEXT_W, "%s: label '%s' is %u px, cell holds %d", where, k->label, lw, CELL_TEXT_W);
        if (k->value) {
            char v[SOFTKEY_VALUE_MAX];
            v[0] = '\0';
            k->value(v, sizeof v);
            uint16_t vw = font_string_width(v, &font_medium);
            CHECK(vw <= CELL_TEXT_W, "%s: '%s' value '%s' is %u px, cell holds %d", where, k->label, v, vw, CELL_TEXT_W);
            CHECK(strlen(v) + 1 < SOFTKEY_VALUE_MAX, "%s: '%s' value '%s' was truncated", where, k->label, v);
        }
    }
}

/* Detector for check 2, so the negative control can run it too. */
static bool press_does_something(const softkey_bar_t *bar, int slot)
{
    unsigned a0 = actions;
    scope_menu_t m0 = scope_menu_get();
    bool pressed = softkey_bar_press(bar, (int8_t)slot);
    return pressed && (actions != a0 || scope_menu_get() != m0);
}

static void reset_world(void)
{
    scope_state_init(scope_state_get());
    scope_view = SCOPE_VIEW_TIME;
    active_channel = 0;
    scope_trig_level_focus = scope_hpos_focus = scope_mask_focus = false;
    g_mask = MASK_PF_EMPTY;
    g_stop = false;
    memset(&g_fft, 0, sizeof g_fft);
    scope_menu_reset();
}

/* Visit a state, run the per-bar checks on whatever bar it shows. */
static void visit(const char *where)
{
    const softkey_bar_t *bar = scope_softkey_bar();
    CHECK(softkey_bar_valid(bar), "%s: softkey_bar_valid() rejects the bar", where);
    check_fits(bar, where);
}

int main(void)
{
    /* 1 + 4: every bar, valid and fitting, in the widest states we can make. */
    const softkey_bar_t *const *all = scope_softkey_all_bars();
    int nbars = 0;
    for (; all[nbars]; nbars++) {
        char where[24];
        snprintf(where, sizeof where, "bar %d", nbars);
        CHECK(softkey_bar_valid(all[nbars]), "%s: softkey_bar_valid() rejects it", where);
        for (int mode = 0; mode < TRIG_COUNT; mode++) {
            reset_world();
            scope_state_get()->trigger.mode = (trigger_mode_t)mode;
            for (int cm = 0; cm < CURSOR_MODE_COUNT; cm++) {
                scope_state_get()->cursor.mode = (cursor_mode_t)cm;
                for (int ms = 0; ms < 4; ms++) {
                    g_mask = ms == 0 ? MASK_PF_EMPTY : ms == 1 ? MASK_PF_TEACHING : MASK_PF_READY;
                    g_stop = (ms == 3);
                    for (int v = 0; v < SCOPE_VIEW_COUNT; v++) {
                        scope_view = (scope_view_t)v;
                        g_fft.window = (fft_window_t)(v % FFT_WINDOW_COUNT);
                        for (int p = 0; p < SCOPE_STRIP_PRESET_COUNT; p++) {
                            scope_strip_preset_set((uint8_t)p);
                            for (int src = 0; src < TRIG_SRC_COUNT; src++) {
                                scope_state_get()->trigger.source = (trigger_source_t)src;
                                scope_state_get()->trigger.edge = (trigger_edge_t)(src & 1);
                                check_fits(all[nbars], where);
                            }
                        }
                    }
                }
            }
        }
    }
    CHECK(nbars >= 7, "expected at least 7 scope bars, found %d", nbars);

    /* 2 + 3: every labelled key in every reachable bar does something. */
    static const char *const states[] = {
        "main", "trigger menu", "measure menu", "measure+mask",
        "ch1 menu", "ch2 menu", "fft view", "xy view",
    };
    for (unsigned s = 0; s < sizeof states / sizeof states[0]; s++) {
        for (int slot = 0; slot < SOFTKEY_N; slot++) {
            char pb[24];
            reset_world();
            switch (s) {
            case 1: softkey_bar_press(scope_softkey_bar(), 2); break;            /* Trigger > */
            case 2: softkey_bar_press(scope_softkey_bar(), 1); break;            /* Measure > */
            case 3: g_mask = MASK_PF_READY; softkey_bar_press(scope_softkey_bar(), 1); break;
            case 4: scope_channel_key(0, pb, sizeof pb); break;
            case 5: scope_channel_key(1, pb, sizeof pb); break;
            case 6: scope_view = SCOPE_VIEW_FFT; break;
            case 7: scope_view = SCOPE_VIEW_XY; break;
            default: break;
            }
            const softkey_bar_t *bar = scope_softkey_bar();
            visit(states[s]);
            if (!bar->key[slot].label) continue;
            const char *label = bar->key[slot].label;
            bool sub = scope_menu_get() != SCOPE_MENU_MAIN;
            CHECK(press_does_something(bar, slot), "%s: '%s' (slot %d) changed nothing", states[s], label, slot);
            if (sub && slot == SOFTKEY_N - 1) {
                char v[SOFTKEY_VALUE_MAX];
                bar->key[slot].value(v, sizeof v);
                CHECK(strcmp(v, "< Back") == 0, "%s: rightmost key reads '%s', not '< Back'", states[s], v);
                CHECK(scope_menu_get() == SCOPE_MENU_MAIN, "%s: Back did not return to the main bar", states[s]);
            }
        }
    }

    /* Acquire: only where the FPGA can do it, and only in the time view. */
    for (int ok = 0; ok < 2; ok++)
        for (int v = 0; v < 2; v++)
            for (uint8_t ch = 0; ch < 2; ch++) {
                char pb[24], val[SOFTKEY_VALUE_MAX];
                reset_world();
                g_acq_ok = ok; g_acq = 0;
                scope_channel_key(ch, pb, sizeof pb);
                if (scope_menu_get() != SCOPE_MENU_CHANNEL) scope_channel_key(ch, pb, sizeof pb);
                scope_view = v ? SCOPE_VIEW_FFT : SCOPE_VIEW_TIME;
                const softkey_t *k = &scope_softkey_bar()->key[2];
                CHECK((k->label != NULL) == (ok && !v), "Acquire key: supported %d, fft %d: label %s", ok, v, k->label ? k->label : "none");
                if (!k->label) continue;
                k->value(val, sizeof val);
                CHECK(!strcmp(val, "Normal") && !k->active(), "Acquire starts at '%s'", val);
                scope_softkey_press(2);
                k->value(val, sizeof val);
                CHECK(!strcmp(val, "Peak") && k->active(), "Acquire after a press: '%s'", val);
                scope_softkey_press(2);
                k->value(val, sizeof val);
                CHECK(!strcmp(val, "Average") && k->active(), "Acquire after two presses: '%s'", val);
                scope_softkey_press(2);
                k->value(val, sizeof val);
                CHECK(!strcmp(val, "Normal") && !k->active(), "Acquire after three presses: '%s'", val);
            }
    g_acq_ok = true; g_acq = 0;

    /* 5: the channel keys. */
    {
        char pb[24];
        reset_world();
        scope_state_t *ss = scope_state_get();
        ss->ch2.enabled = false;
        scope_channel_key(1, pb, sizeof pb);
        CHECK(ss->ch2.enabled && active_channel == 1 && scope_menu_get() == SCOPE_MENU_CHANNEL,
              "CH2 off -> press: want on, selected, menu open (popup '%s')", pb);
        scope_channel_key(0, pb, sizeof pb);
        CHECK(ss->ch1.enabled && active_channel == 0 && scope_menu_get() == SCOPE_MENU_CHANNEL,
              "CH1 on, CH2's menu open -> CH1: want CH1 selected and its menu");
        scope_channel_key(0, pb, sizeof pb);
        CHECK(!ss->ch1.enabled && scope_menu_get() == SCOPE_MENU_MAIN && active_channel == 1,
              "CH1 with its menu open -> press: want CH1 off, main bar, CH2 selected (popup '%s')", pb);
        CHECK(strcmp(pb, "CH1 off") == 0, "popup reads '%s'", pb);
        scope_menu_reset();
        scope_channel_key(1, pb, sizeof pb);
        CHECK(ss->ch2.enabled && scope_menu_get() == SCOPE_MENU_CHANNEL,
              "CH2 on, menu closed -> press: want its menu, NOT off");
    }

    /* 6: who owns the arrows. */
    {
        char pb[24];
        reset_world();
        scope_hpos_focus = true;
        softkey_bar_press(scope_softkey_bar(), 2);           /* Trigger > */
        CHECK(scope_trig_level_focus && !scope_hpos_focus, "trigger menu must lend the arrows to the level");
        softkey_bar_press(scope_softkey_bar(), 3);           /* < Back */
        CHECK(!scope_trig_level_focus, "Back from the trigger menu must take the arrows back");
        scope_trig_level_focus = true;
        scope_channel_key(0, pb, sizeof pb);
        CHECK(!scope_trig_level_focus && !scope_hpos_focus && !scope_mask_focus,
              "a channel menu must give the arrows to V/div");
        /* The Level key is lit only while the arrows really move the level. */
        reset_world();
        softkey_bar_press(scope_softkey_bar(), 2);
        CHECK(scope_softkey_bar()->key[2].active(), "Level not lit with the arrows on it");
        scope_state_get()->cursor.mode = CURSOR_VERTICAL;
        CHECK(!scope_softkey_bar()->key[2].active(), "Level lit while the cursors own the arrows");
    }

    /* 6b: the bar hiding does not take the arrows (#202 bench, 2026-12-30:
     * with Arrows on Position, a 5 s pause turned UP/DOWN into V/div with
     * nothing on screen to say so), and the top bar's tag says who has them. */
    {
        scope_state_t *ss = scope_state_get();
        uint8_t ch = 9;
        reset_world();
        CHECK(scope_arrows_tag(&ch) == NULL, "V/div must have no tag");
        scope_hpos_focus = true;
        scope_softkeys_timeout();
        CHECK(scope_hpos_focus && !scope_trig_level_focus, "the bar hiding took Position from the arrows");
        CHECK(scope_arrows_tag(&ch) && strcmp(scope_arrows_tag(&ch), "Pos") == 0 && ch == 0,
              "Position on CH1: want tag Pos in box 0");
        active_channel = 1;
        CHECK(scope_arrows_tag(&ch) && ch == 1, "Position on CH2: want box 1");

        reset_world();
        softkey_bar_press(scope_softkey_bar(), 2);           /* Trigger > lends the level */
        scope_softkeys_timeout();
        CHECK(scope_menu_get() == SCOPE_MENU_MAIN, "the timeout must still close the menu");
        CHECK(scope_trig_level_focus, "the bar hiding took the level from the arrows");
        ss->trigger.source = TRIG_SRC_CH2;
        active_channel = 0;
        CHECK(scope_arrows_tag(&ch) && strcmp(scope_arrows_tag(&ch), "Lvl") == 0 && ch == 0,
              "level, CH1 selected, CH2 the source: want tag Lvl in the selected box (0); "
              "in the source's box it jumped between boxes as Arrows cycled (unit #1)");
        ss->trigger.source = TRIG_SRC_CH1;
        /* One box through the whole Arrows cycle, whatever the source. */
        for (int src = 0; src < 2; src++)
            for (uint8_t sel = 0; sel < 2; sel++) {
                ss->trigger.source = src ? TRIG_SRC_CH2 : TRIG_SRC_CH1;
                active_channel = sel;
                for (int k = 0; k < 2; k++) {
                    scope_trig_level_focus = (k == 0);
                    scope_hpos_focus = (k == 1);
                    ch = 9;
                    (void)scope_arrows_tag(&ch);
                    CHECK(ch == sel, "source CH%d, CH%u selected, %s: tag in box %u", src + 1,
                          (unsigned)sel + 1u, k ? "Position" : "level", (unsigned)ch);
                }
            }
        scope_trig_level_focus = scope_hpos_focus = false;
        ss->trigger.source = TRIG_SRC_CH1;
        active_channel = 0;

        /* The tag and the Arrows key's value agree in every state. */
        for (int st = 0; st < 6; st++) {
            reset_world();
            switch (st) {
            case 1: scope_hpos_focus = true; break;
            case 2: scope_trig_level_focus = true; break;
            case 3: scope_mask_focus = true; break;                       /* no mask: V/div */
            case 4: scope_mask_focus = true; g_mask = MASK_PF_READY; break;
            case 5: ss->cursor.mode = CURSOR_VERTICAL; scope_hpos_focus = true; break;
            default: break;
            }
            const bool tagged = scope_arrows_tag(NULL) != NULL;
            CHECK(tagged == scope_softkey_bar()->key[0].active(),
                  "state %d: tag %s but the Arrows key %s", st, tagged ? "shown" : "absent",
                  scope_softkey_bar()->key[0].active() ? "is lit" : "is not");
        }
        g_mask = MASK_PF_EMPTY;
        reset_world();
    }

    /* 6b: the Level value in volts (#146) fits its cell at every level from
     * code 28 to 254, half codes too, at every gain from 0.1 mV to 3 V a
     * count (the table spans about 0.4 mV x1 to 0.2 V x10), with 0 V at the
     * centre and at both ends of the vertical position's travel. */
    {
        reset_world();
        softkey_bar_press(scope_softkey_bar(), 2);           /* Trigger > */
        const softkey_t *k = &scope_softkey_bar()->key[2];
        CHECK(k->value != NULL && strcmp(k->label, "Level") == 0, "trigger menu key 2 is not Level");
        int worst = 0; char wv[SOFTKEY_VALUE_MAX] = "";
        static const int32_t zeros[] = { 156 * 16, 28 * 16, 228 * 16 };
        for (unsigned zi = 0; zi < 3; zi++)
        for (float vpc = 0.0001f; vpc < 3.0f; vpc *= 1.07f) {
                g_trig_zero = zeros[zi];
            for (int32_t q4 = 28 * 16; q4 <= 254 * 16; q4 += 8) {
                char v[SOFTKEY_VALUE_MAX];
                g_trig_q4 = q4; g_trig_vpc = vpc;
                k->value(v, sizeof v);
                const int w = font_string_width(v, &font_medium);
                if (w > worst) { worst = w; snprintf(wv, sizeof wv, "%s", v); }
                CHECK(strchr(v, 'V') != NULL, "Level with a gain shows '%s', not volts", v);
            }
        }
        CHECK(worst <= CELL_TEXT_W, "widest Level value '%s' is %d px, cell holds %d", wv, worst, CELL_TEXT_W);
        g_trig_q4 = 156 * 16; g_trig_vpc = 0.0f; g_trig_zero = 156 * 16;
        char v[SOFTKEY_VALUE_MAX];
        k->value(v, sizeof v);
        CHECK(strcmp(v, "code 156") == 0, "Level without a gain shows '%s', want the code", v);
        g_trig_q4 = 254 * 16;
    }

    /* 7: bars follow the view. */
    {
        reset_world();
        const softkey_bar_t *time_bar = scope_softkey_bar();
        scope_view = SCOPE_VIEW_FFT;
        CHECK(scope_softkey_bar() != time_bar, "FFT view shows the time-view bar");
        scope_view = SCOPE_VIEW_TIME;
        softkey_bar_press(scope_softkey_bar(), 1);            /* Measure > */
        CHECK(scope_menu_get() == SCOPE_MENU_MEASURE, "Measure did not open");
        scope_view = SCOPE_VIEW_WATERFALL;                    /* changed from the shell */
        scope_softkey_press(0);
        CHECK(scope_menu_get() == SCOPE_MENU_MAIN, "Measure menu stayed open over a waterfall");
    }

    /* 8: the Measure menu's keys stay put whatever the mask is doing (slice 2,
     * 2026-12-16: "Stop fail" used to appear in slot 2 only with a mask), and
     * the Mask key's cycle comes back to Off. */
    {
        reset_world();
        softkey_bar_press(scope_softkey_bar(), 1);            /* Measure > */
        const char *ref[SOFTKEY_N];
        for (int i = 0; i < SOFTKEY_N; i++) ref[i] = scope_softkey_bar()->key[i].label;
        CHECK(ref[2] && strcmp(ref[2], "Readout") == 0, "Measure slot 2 is '%s', not Readout", ref[2] ? ref[2] : "(none)");
        for (int ms = 0; ms < 4; ms++) {
            g_mask = ms == 0 ? MASK_PF_EMPTY : ms == 1 ? MASK_PF_TEACHING : MASK_PF_READY;
            g_stop = (ms == 3);
            for (int i = 0; i < SOFTKEY_N; i++)
                CHECK(scope_softkey_bar()->key[i].label == ref[i],
                      "Measure slot %d moves with the mask state (%d)", i, ms);
        }
        g_mask = MASK_PF_EMPTY; g_stop = false;
        char v[SOFTKEY_VALUE_MAX];
        static const char *const want[] = { "Teach", "Off" };
        for (int i = 0; i < 2; i++) {
            softkey_bar_press(scope_softkey_bar(), 1);
            scope_softkey_bar()->key[1].value(v, sizeof v);
            CHECK(strcmp(v, want[i]) == 0, "Mask press %d reads '%s', want '%s'", i, v, want[i]);
        }
        g_mask = MASK_PF_READY; g_stop = true;                /* a taught mask */
        scope_softkey_bar()->key[1].value(v, sizeof v);
        CHECK(strcmp(v, "Stop") == 0, "a taught mask reads '%s', want 'Stop'", v);
        static const char *const want2[] = { "On", "Off" };
        for (int i = 0; i < 2; i++) {
            softkey_bar_press(scope_softkey_bar(), 1);
            scope_softkey_bar()->key[1].value(v, sizeof v);
            CHECK(strcmp(v, want2[i]) == 0, "taught Mask press %d reads '%s', want '%s'", i, v, want2[i]);
        }
        /* Readout cycles every preset and its value names it. */
        scope_strip_preset_set(0);
        for (int i = 0; i < SCOPE_STRIP_PRESET_COUNT; i++) {
            scope_softkey_bar()->key[2].value(v, sizeof v);
            CHECK(strcmp(v, scope_strip_preset_name((uint8_t)i)) == 0, "Readout shows '%s' on preset %d", v, i);
            softkey_bar_press(scope_softkey_bar(), 2);
        }
        CHECK(scope_strip_preset_get() == 0, "Readout does not wrap");
    }

    /* 9: the trigger menu's Slope key names source and edge. */
    {
        char v[SOFTKEY_VALUE_MAX];
        reset_world();
        softkey_bar_press(scope_softkey_bar(), 2);            /* Trigger > */
        CHECK(strcmp(scope_softkey_bar()->key[1].label, "Slope") == 0, "trigger slot 1 is not Slope");
        scope_state_get()->trigger.source = TRIG_SRC_CH2;
        scope_state_get()->trigger.edge = TRIG_FALLING;
        scope_softkey_bar()->key[1].value(v, sizeof v);
        CHECK(strcmp(v, "CH2 v") == 0, "Slope reads '%s' for CH2 falling", v);
    }

    /* Negative controls: the checks must be able to fail. */
    {
        softkey_bar_t bad = {{ { "Label", NULL, NULL, NULL }, { NULL, NULL, NULL, NULL },
                               { NULL, NULL, NULL, NULL }, { NULL, NULL, NULL, NULL } }};
        CHECK(!softkey_bar_valid(&bad), "negative control: a label with no handler passed");
        reset_world();
        /* The detector must report "nothing" for a press that runs nothing,
         * and "something" for one that runs an action. (Mutating the real
         * tables -- a Measure key that opens nothing, a "Back" without the
         * arrow, a label 6 px too wide, a Measure menu left over an FFT --
         * each fails this test; checked when it was written, 2026-12-15.) */
        softkey_bar_t none = {{ { NULL, NULL, NULL, NULL }, { NULL, NULL, NULL, NULL },
                                { NULL, NULL, NULL, NULL }, { NULL, NULL, NULL, NULL } }};
        softkey_bar_t acts = {{ { "Acts", NULL, scope_key_trig_50, NULL }, { NULL, NULL, NULL, NULL },
                                { NULL, NULL, NULL, NULL }, { NULL, NULL, NULL, NULL } }};
        CHECK(!press_does_something(&none, 0), "negative control: an empty slot 'did something'");
        CHECK(press_does_something(&acts, 0), "control: a key that runs an action was not detected");
    }

    printf("test_scope_softkey: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
