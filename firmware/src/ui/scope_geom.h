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
 * volts/div", scope_cal.h). With the softkey bar along the bottom it is
 * 192 px tall: 8 divisions of 24 px, 32 counts per division, the same
 * SCOPE_CAL_COUNTS_PER_DIV as the 206 px plot had (26 px x 256/206 = 32.3).
 * So the volts/div labels did not change meaning. scope_ui.c asserts both
 * facts at compile time.
 */
#ifndef SCOPE_GEOM_H
#define SCOPE_GEOM_H

#include "lcd.h"            /* LCD_WIDTH, LCD_HEIGHT */

#define SCOPE_PLOT_TOP      18                          /* below the status bar */
#define SCOPE_PLOT_BOT      (LCD_HEIGHT - 30)           /* = SOFTKEY_BAR_Y (asserted in scope_ui.c) */
#define SCOPE_PLOT_H        (SCOPE_PLOT_BOT - SCOPE_PLOT_TOP)   /* 192 */
#define SCOPE_GRID_DIVS     8
#define SCOPE_GRID_PX       (SCOPE_PLOT_H / SCOPE_GRID_DIVS)    /* 24 */

#endif /* SCOPE_GEOM_H */
