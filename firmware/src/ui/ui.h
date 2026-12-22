/*
 * OpenScope 2C53T - UI Types and Declarations
 *
 * Common types, enums, and function prototypes shared across
 * all UI drawing modules and the main task code.
 */

#ifndef UI_H
#define UI_H

#include <stdint.h>
#include <stdbool.h>

/* ═══════════════════════════════════════════════════════════════════
 * Enums (shared between main.c tasks and UI drawing code)
 * ═══════════════════════════════════════════════════════════════════ */

/* Device modes (matching original firmware structure) */
typedef enum {
    MODE_OSCILLOSCOPE = 0,
    MODE_MULTIMETER,
    MODE_SIGNAL_GEN,
    MODE_SETTINGS,
    MODE_COUNT
} device_mode_t;

typedef enum {
    STARTUP_SCOPE = 0,
    STARTUP_METER,
    STARTUP_COUNT
} startup_mode_t;

/* Display commands sent via queue */
typedef enum {
    DCMD_DRAW_SPLASH = 0,
    DCMD_DRAW_SCOPE,
    DCMD_DRAW_METER,
    DCMD_DRAW_SIGGEN,
    DCMD_DRAW_SETTINGS,
    DCMD_DRAW_STATUS_BAR,
    DCMD_REDRAW_ALL,
#ifdef FEATURE_FFT
    DCMD_DRAW_FFT,
#endif
    /* Not a real command: what the display task rewrites a received command
     * to while ui_modal_active, so it falls through to `default:` untouched.
     * Never send this. */
    DCMD_NONE_MODAL_DROP = 0xFE,
} display_cmd_t;

/* Button IDs */
typedef enum {
    BTN_NONE = 0,
    BTN_CH1,
    BTN_CH2,
    BTN_MOVE,
    BTN_SELECT,
    BTN_TRIGGER,
    BTN_PRM,
    BTN_AUTO,
    BTN_SAVE,
    BTN_MENU,
    BTN_UP,
    BTN_DOWN,
    BTN_LEFT,
    BTN_RIGHT,
    BTN_OK,
    BTN_POWER,
} button_id_t;

#ifdef FEATURE_FFT
/* Oscilloscope sub-view (time domain vs FFT) */
typedef enum {
    SCOPE_VIEW_TIME = 0,
    SCOPE_VIEW_FFT,
    SCOPE_VIEW_SPLIT,
    SCOPE_VIEW_WATERFALL,
    SCOPE_VIEW_XY,          /* Lissajous: CH1 -> X, CH2 -> Y */
    SCOPE_VIEW_COUNT
} scope_view_t;
#endif

/* ═══════════════════════════════════════════════════════════════════
 * Extern globals (defined in main.c, used by UI modules)
 * ═══════════════════════════════════════════════════════════════════ */

extern volatile device_mode_t current_mode;
extern volatile startup_mode_t startup_mode;
extern volatile uint32_t      uptime_seconds;
extern volatile int8_t        settings_selected;  /* Selected menu item index */
extern volatile int8_t        settings_depth;      /* 0=top, 1=sub-menu, 2=about, 3=osc-math, 4=component, 5=resistor, 6=Bode, 7=alternator */
extern volatile int8_t        settings_sub_selected; /* Sub-menu selection */
extern volatile uint8_t       active_channel;      /* 0=CH1, 1=CH2 (for scope adjustments) */
extern volatile uint8_t       meter_submode;       /* 0-10: current meter sub-mode */
extern volatile uint8_t       meter_layout;        /* 0=full, 1=chart, 2=stats, 3=fuse */
extern volatile uint32_t      meter_screen_draw_count; /* Incremented by draw_meter_screen() */
extern volatile uint32_t      meter_screen_full_clear_count;
extern volatile uint32_t      meter_screen_partial_clear_count;
extern volatile uint32_t      meter_screen_last_draw_us;
extern volatile uint32_t      meter_screen_max_draw_us;
extern volatile uint32_t      meter_screen_over_budget_count;
extern volatile uint32_t      meter_screen_last_reading_display_update;
extern volatile uint8_t       meter_screen_last_full_clear;
extern volatile uint8_t       meter_screen_last_live;  /* Last draw used same-submode data */
extern volatile uint8_t       meter_screen_last_continuity_flash;
extern volatile bool          meter_rel_enabled;   /* Relative/delta mode */
extern volatile float         meter_rel_reference; /* Zero reference value */
extern volatile bool          meter_hold_enabled;  /* Auto-hold mode */
extern volatile bool          meter_hold_locked;   /* Hold captured a reading */
extern volatile float         meter_hold_value;    /* Captured hold value */
extern volatile uint8_t       fuse_type;           /* fuse_type_t: ATO, Mini, etc. */
extern volatile uint8_t       fuse_rating_idx;     /* Index into fuse table for selected type */
extern volatile uint8_t       fuse_view;           /* FUSE_VIEW_DETAIL/MULTI/SCAN */
extern volatile float         fuse_scan_threshold_mv; /* Pass/fail threshold in mV */

/* Modal overlay lock (defined in main.c) — while true the display task
 * renders nothing, so an overlay drawn from another task survives. Owner
 * must clear it and send DCMD_REDRAW_ALL to hand the screen back. */
extern volatile bool          ui_modal_active;

/* Scope feature toggles (defined in main.c) */
extern volatile bool          math_enabled;
extern volatile uint8_t       math_op;        /* math_op_t cast */
extern volatile bool          persist_enabled;

#define SETTINGS_ITEM_COUNT     13
#define SETTINGS_OSC_ITEM_COUNT 9
#define SETTINGS_ABOUT_LINES    5
#define METER_SUBMODE_COUNT     11
/* Meter views (softkey UI, 2026-10-06), cycled by the View softkey (PRM):
 * Big -> Graph -> Stats -> Limits -> Fuse. Numbering keeps saved settings
 * meaningful: 0 was "Full", now the big reading that replaced it. */
#define METER_LAYOUT_COUNT      5
#define METER_LAYOUT_BIG        0
#define METER_LAYOUT_FULL       METER_LAYOUT_BIG   /* old name */
#define METER_LAYOUT_CHART      1   /* "Graph" */
#define METER_LAYOUT_STATS      2
#define METER_LAYOUT_FUSE       3
#define METER_LAYOUT_LIMITS     4   /* pass/fail against Low/High */

/* Fuse tester sub-views (cycled with SELECT in fuse layout) */
#define FUSE_VIEW_DETAIL        0   /* Single fuse: picture, current, bar, drop, R */
#define FUSE_VIEW_MULTI         1   /* "Table": all ratings of the type */
#define FUSE_VIEW_SCAN          2   /* DRAW / NO DRAW for walking a fuse box */
#define FUSE_VIEW_TYPES         3   /* "Which fuse is this?" reference page */
#define FUSE_VIEW_COUNT         4

#ifdef FEATURE_FFT
#include "fft.h"
#include "fft_test_signals.h"
#include "shared_mem.h"   /* waterfall history is a sub-tenant of the FFT pool region */
extern volatile scope_view_t scope_view;

/* Scope time view: what UP/DOWN adjust. false = volts/div of the active
 * channel (the default), true = the hardware trigger level. Toggled by MOVE
 * (2026-09-22). Read by the renderer to highlight the level marker. */
extern volatile bool scope_trig_level_focus;

/* Scope time view: LEFT/RIGHT move the trigger point on screen instead of
 * changing the timebase. MOVE cycles V/div -> Trig level -> Position. */
extern volatile bool scope_hpos_focus;
/* MOVE's fourth stage (mask tolerance), only while a mask exists. */
extern volatile bool scope_mask_focus;
/* Post a button press into the input queue (shell `btn`). */
bool input_inject_button(button_id_t b);
/* Queue the full repaint a MODE press ends with (main.c). */
bool ui_request_redraw_all(void);

/* Where the trigger point landed in the last drawn window (column, -1 = free
 * run) and how it was found (0 none, 1 soft midline, 2 hardware level
 * crossing of a time-ordered record). */
int32_t scope_ui_trig_x_actual(void);
/* Over any scope view while fpga_wrong_design(): what is wrong, what to do. */
void    draw_fpga_design_notice(void);
/* Repaint the mask pass/fail readout (right half of the strip's CH2 row) --
 * main.c calls it when scope_mask_epoch() moves. */
void scope_ui_mask_slot_refresh(void);
/* Repaint the measurement strip below the plot (main.c: after every full
 * scope render, and throttled on new frames). */
void scope_ui_strip_refresh(void);
uint8_t scope_ui_trig_anchor(void);
extern fft_result_t     fft_result;
#endif

/* ═══════════════════════════════════════════════════════════════════
 * UI Drawing Function Prototypes
 * ═══════════════════════════════════════════════════════════════════ */

/* status_bar.c */
void draw_status_bar(void);
void draw_gen_sign(void);
void status_bar_invalidate(void);
void draw_info_bar(void);
void draw_splash(void);

/* scope_ui.c */
void draw_scope_grid(void);
/* The synthetic demo signal (a sine on the time view, a square on the FFT)
 * stands in before the first capture in builds that have no live capture.
 * The live-capture builds (FPGA_WARM_HANDOFF_TEST: coldtrace and its
 * variants) compile it out: until the first record they draw an empty grid,
 * so nothing fake reaches a user's screen, not even for the half second
 * before capture starts. */
#if defined(FPGA_WARM_HANDOFF_TEST) && FPGA_WARM_HANDOFF_TEST
#define SCOPE_DEMO_REACHABLE 0
#else
#define SCOPE_DEMO_REACHABLE 1
#endif

void draw_demo_waveform(uint32_t frame);
void draw_scope_screen(uint32_t frame);
void draw_scope_live_frame(void);  /* flicker-free trace-band update; falls
                                      back to draw_scope_screen for popups/
                                      cursors (see main.c scope branch) */
void scope_show_popup(const char *text);
bool scope_popup_active(void);
/* Popups raised outside the scope (softkey UI P0). The display task calls
 * this every loop in non-scope modes: 0 = nothing to do, 1 = drew the box,
 * 2 = it just expired -- repaint the screen underneath. */
int  ui_popup_overlay_service(bool screen_repainted);
void ui_popup_overlay_cancel(void);

/* The renderer's software display trigger, exported for bench validation
 * (`spi3 frame`): index the drawn window starts at for the CURRENT scope
 * state; 0 = free-run (disabled / flat signal / no crossing). */
uint16_t scope_ui_soft_trigger_offset(const volatile uint8_t *src_buf);

/* Advance the quick-change popup on the flicker-free render path, painting the
 * box once on the frame it first appears. draw_scope_live_frame() steps the
 * trace band around the popup rectangle, so the box is never repainted while
 * it is up and the band restores itself once the countdown ends. Only the
 * incremental path needs this; the full path's draw_popup() does both jobs. */
void scope_popup_overlay_tick(void);
#ifdef FEATURE_FFT
void draw_fft_screen(void);
void draw_split_screen(uint32_t frame);
void draw_waterfall_screen(void);
void draw_xy_screen(void);
void scope_xy_note_view(bool xy);    /* display task, every scope frame: X-Y entry/exit */
#endif

/* meter_ui.c */
void draw_meter_screen(void);
void meter_screen_invalidate(void);
bool meter_screen_needs_periodic_redraw(void);
void meter_reset_minmaxavg(void);
void meter_toggle_relative(void);
void meter_toggle_hold(void);
/* Softkey UI (docs/specs/platform/softkey-ui.md) */
void     meter_hold_toggle_now(void);     /* OK: freeze the shown reading / back to live */
void     meter_hold_release(void);
bool     meter_hold_is_on(void);
void     meter_function_step(int8_t dir); /* next/previous function (MOVE, LEFT/RIGHT) */
void     meter_limits_nudge(int8_t dir);  /* UP/DOWN in the Limits view */
bool     meter_softkey_press(int8_t slot);
void     meter_softkeys_draw(void);
uint32_t meter_softkeys_epoch(void);
float    meter_continuity_threshold(void);   /* continuity beeps below this (Ohm) */
void meter_toggle_debug_overlay(void);

/* fuse_ui.c */
/* drop_decimals: -1 = no DC-volts reading yet, -2 = the meter is on another
 * function (settings can restore Fuse view with one); steady = the reading
 * has settled (no verdict until it has: open leads wander, F47); repaint =
 * the meter just cleared the screen. drop_mv already has the lead cal taken
 * off. */
void draw_fuse_screen(float drop_mv, int8_t drop_decimals, bool steady, bool repaint);
void fuse_rating_press(void);
void fuse_threshold_press(void);
void fuse_cycle_view(void);
void fuse_next_rating(void);
void fuse_prev_rating(void);
void fuse_next_type(void);
void fuse_prev_type(void);
const char *meter_submode_name(uint8_t submode);
const char *startup_mode_name(startup_mode_t mode);
void startup_mode_set(startup_mode_t mode);
void startup_mode_adjust(int dir);

/* siggen_ui.c */
void draw_siggen_screen(uint32_t frame);
void draw_siggen_hints(void);      /* in the bottom bar */

/* settings_ui.c */
void draw_settings_screen(void);
void draw_health_panel(uint16_t y_start);

/* component_ui.c */
void draw_component_test_screen(void);

/* bode_ui.c */
void draw_bode_screen(void);

/* alternator_ui.c. The service runs on every display tick, whatever is on the
 * screen: it borrows the scope while the page is open and gives it back after.
 * True when there is something new to draw. */
bool alternator_ui_service(void);
void alternator_ui_hold(void);
void alternator_ui_report(char *out, uint32_t n);
void draw_alternator_screen(void);
void draw_alternator_values(void);

/* resistor_calc_ui.c */
void draw_resistor_calc_screen(void);
void resistor_calc_init(void);
void resistor_calc_move_band(int direction);
void resistor_calc_change_color(int direction);
void resistor_calc_simulate_measure(void);
float resistor_calc_get_value(void);

#endif /* UI_H */
