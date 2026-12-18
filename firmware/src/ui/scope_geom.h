/*
 * Scope plot geometry -- ONE definition, shared by everything that converts
 * between screen pixels and ADC counts.
 *
 * Until 2026-12-15 these numbers lived in four places that had to be kept in
 * step by hand: scope_ui.c (SCOPE_TOP/SCOPE_BOT), scope_state.h (the cursor
 * clamp), fpga.c (the trigger level -> reg 0x08 map, a literal 206) and
 * persistence.h (a literal 206). The softkey bar (softkey UI P2) moved the
 * bottom edge, which is exactly the change that would have left one of them
 * behind.
 *
 * The plot shows 256 ADC counts top to bottom whatever its height ("true
 * volts/div", scope_cal.h). Below it sit the measurement strip (two rows,
 * one per channel, slice 2 of P2, 2026-12-16) and the softkey bar, which
 * leaves 168 px: 8 divisions of 21 px, 32 counts per division, the same
 * SCOPE_CAL_COUNTS_PER_DIV as the 206 px plot had (26 px x 256/206 = 32.3)
 * and slice 1's 192 px (24 px). Any height that is a multiple of 8 keeps
 * the volts/div labels' meaning; scope_ui.c asserts it at compile time.
 *
 * Two heights since the Softkeys setting (scope_layout.h, 2026-12-18): the
 * 168 px above ("short") and 216 px ("tall", 8 x 27 px) when the bar and
 * strip may hide. SCOPE_PLOT_BOT/_H and SCOPE_GRID_PX are therefore values
 * of the moment, not constants; size arrays with SCOPE_PLOT_H_MAX.
 */
#ifndef SCOPE_GEOM_H
#define SCOPE_GEOM_H

#include "lcd.h"            /* LCD_WIDTH, LCD_HEIGHT */

#define SCOPE_PLOT_TOP      18                          /* below the status bar */
#define SCOPE_STRIP_ROW_H   12                          /* font_small's height */
#define SCOPE_STRIP_H       (2 * SCOPE_STRIP_ROW_H)     /* one row per channel */
#define SCOPE_STRIP_Y       (LCD_HEIGHT - 30 - SCOPE_STRIP_H)   /* 186; + H = SOFTKEY_BAR_Y (asserted) */
#define SCOPE_PLOT_BOT_SHORT  SCOPE_STRIP_Y
#define SCOPE_PLOT_BOT_TALL   (SCOPE_PLOT_TOP + 216)        /* 234; 6 rows to spare below */
#define SCOPE_PLOT_H_MAX      (SCOPE_PLOT_BOT_TALL - SCOPE_PLOT_TOP)

/* Written by the display task only (scope_layout_latch). */
extern uint16_t g_scope_plot_bot;
extern uint16_t g_scope_vis_bot;

#define SCOPE_PLOT_BOT      ((int)g_scope_plot_bot)
#define SCOPE_VIS_BOT       ((int)g_scope_vis_bot)      /* plot rows from here down are under the bar */
#define SCOPE_PLOT_H        (SCOPE_PLOT_BOT - SCOPE_PLOT_TOP)   /* 168 or 216 */
#define SCOPE_GRID_DIVS     8
#define SCOPE_GRID_PX       (SCOPE_PLOT_H / SCOPE_GRID_DIVS)    /* 21 or 27 */

/* trigger.level is in rows of the SHORT plot whatever the plot is now, so a
 * level keeps its voltage (and its saved value) when the layout changes. */
#define SCOPE_LEVEL_SPAN    (SCOPE_PLOT_BOT_SHORT - SCOPE_PLOT_TOP)

#endif /* SCOPE_GEOM_H */
