/*
 * Scope screen layout: is the softkey bar (with the measurement strip) on
 * screen, and how tall is the plot? (docs/specs/platform/softkey-ui.md, the
 * screen-space item opened by #146.)
 *
 *   Always     bar and strip always on; plot 168 px. The default.
 *   Auto-hide  plot 216 px. A softkey press with the bar hidden only brings
 *              the bar up; with it up, the keys do what it says.
 *   Off        plot 216 px. The softkeys act at once. The main bar never
 *              shows; a menu shows its labels while it is open.
 *
 * In the last two, the bar and strip go away SCOPE_BARS_HOLD_MS after the
 * last key press, or on leaving a menu. The same timer returns the arrows to
 * volts/div, so a borrowed arrow key never outlives its label.
 *
 * Time view: the plot keeps its 216 px and the bar covers the bottom of it,
 * so the trace does not move when the bar comes and goes. FFT, Split and X-Y
 * repaint everything each frame, so they resize instead. The waterfall has
 * 56 rows of history, enough for the 168 px plot only: there the bar stays.
 *
 * Two copies of "is the bar up": the input task changes the live one, the
 * display task latches it once a frame (scope_layout_latch) and draws from
 * the latched one, so a frame never mixes two layouts.
 *
 * No hardware, no RTOS: host-tested in tests/test_scope_layout.c.
 */
#ifndef SCOPE_LAYOUT_H
#define SCOPE_LAYOUT_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    SCOPE_BARS_ALWAYS = 0,      /* 0: what a settings record from before this reads as */
    SCOPE_BARS_AUTO,
    SCOPE_BARS_OFF,
    SCOPE_BARS_MODE_COUNT
} scope_bars_mode_t;

typedef enum {
    SCOPE_LAYOUT_OVERLAY = 0,   /* time view: the bar covers the plot */
    SCOPE_LAYOUT_RESIZE,        /* FFT, Split, X-Y: the plot makes room */
    SCOPE_LAYOUT_FIXED          /* waterfall: the bar stays */
} scope_layout_kind_t;

#define SCOPE_BARS_HOLD_MS  5000u

void              scope_bars_mode_set(scope_bars_mode_t m);
scope_bars_mode_t scope_bars_mode_get(void);
const char       *scope_bars_mode_name(void);

/* ── input task ── */
/* A softkey is about to act. False: it only brought the bar up (Auto-hide). */
bool scope_bars_softkey(uint32_t now_ms);
/* A key has acted. menu_was / menu_is: a submenu open before / after. */
void scope_bars_after_key(bool menu_was, bool menu_is, uint32_t now_ms);
/* Leaving the scope: hide at once. */
void scope_bars_hide(void);

/* ── display task ── */
/* True once when the hold time runs out; the caller closes the menu. */
bool scope_bars_expired(uint32_t now_ms);
/* Take over the live state for this frame. True if the layout changed. */
bool scope_layout_latch(scope_layout_kind_t kind);
bool scope_bars_shown(void);        /* latched: draw the bar and strip */

#endif /* SCOPE_LAYOUT_H */
