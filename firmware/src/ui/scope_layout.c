/* Scope screen layout -- see scope_layout.h. */
#include "scope_layout.h"
#include "scope_geom.h"

uint16_t g_scope_plot_bot = SCOPE_PLOT_BOT_SHORT;
uint16_t g_scope_vis_bot  = SCOPE_PLOT_BOT_SHORT;

static volatile uint8_t  g_mode = SCOPE_BARS_ALWAYS;
static volatile bool     g_up;          /* live: the bar is up (Auto-hide, Off) */
static volatile bool     g_timing;      /* the hold timer runs */
static volatile uint32_t g_last_key_ms;
static bool              g_shown = true;

void scope_bars_mode_set(scope_bars_mode_t m)
{
    g_mode = (m < SCOPE_BARS_MODE_COUNT) ? (uint8_t)m : (uint8_t)SCOPE_BARS_ALWAYS;
    g_up = false;
    g_timing = false;
}

scope_bars_mode_t scope_bars_mode_get(void) { return (scope_bars_mode_t)g_mode; }

const char *scope_bars_mode_name(void)
{
    static const char *const names[SCOPE_BARS_MODE_COUNT] = { "Always", "Auto-hide", "Off" };
    return names[g_mode];
}

static void key_at(uint32_t now_ms)
{
    g_last_key_ms = now_ms;             /* before g_timing: the display task reads both */
    g_timing = true;
}

bool scope_bars_softkey(uint32_t now_ms)
{
    if (g_mode != SCOPE_BARS_AUTO || g_up)
        return true;
    key_at(now_ms);
    g_up = true;
    return false;
}

void scope_bars_after_key(bool menu_was, bool menu_is, uint32_t now_ms)
{
    if (g_mode == SCOPE_BARS_ALWAYS)
        return;
    key_at(now_ms);
    if (menu_is)
        g_up = true;
    else if (menu_was || g_mode == SCOPE_BARS_OFF)
        g_up = false;
}

void scope_bars_hide(void)
{
    g_up = false;
    g_timing = false;
}

bool scope_bars_expired(uint32_t now_ms)
{
    if (!g_timing || (int32_t)(now_ms - g_last_key_ms) < (int32_t)SCOPE_BARS_HOLD_MS)
        return false;
    scope_bars_hide();
    return true;
}

bool scope_layout_latch(scope_layout_kind_t kind)
{
    const bool fixed = (g_mode == SCOPE_BARS_ALWAYS) || kind == SCOPE_LAYOUT_FIXED;
    const bool shown = fixed || g_up;
    const uint16_t bot = (fixed || (shown && kind == SCOPE_LAYOUT_RESIZE))
                       ? SCOPE_PLOT_BOT_SHORT : SCOPE_PLOT_BOT_TALL;
    const bool changed = (shown != g_shown) || (bot != g_scope_plot_bot);
    g_shown = shown;
    g_scope_plot_bot = bot;
    g_scope_vis_bot  = shown ? SCOPE_PLOT_BOT_SHORT : bot;
    return changed;
}

bool scope_bars_shown(void) { return g_shown; }
