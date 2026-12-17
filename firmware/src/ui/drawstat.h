#ifndef DRAWSTAT_H
#define DRAWSTAT_H
/*
 * Display cost counters (2026-12-16).
 *
 * How long each kind of repaint takes and how much it writes to the panel,
 * so display work is measured before and after instead of judged by eye.
 * `ui drawstat` prints the table and `ui drawstat reset` clears it.
 *
 * Time is wall time from the DWT cycle counter (fault_init enables it), on
 * the display task, which has the lowest priority: a draw that a higher
 * task preempts is charged for the preemption. That is what the screen
 * sees, so it is the right number, but expect max to be noisy.
 *
 * `away` (EXP-97) is the part of that wall time the display task spent
 * switched out, from FreeRTOS's task-switch trace hooks (FreeRTOSConfig.h):
 * wall - away is the draw's own cost plus interrupt time, which the hooks
 * cannot see. Without it a slow kind could be the drawing or the tasks
 * above it, and the two need opposite fixes.
 *
 * Pixels and windows come from the LCD driver (lcd_stat_px, lcd_stat_win):
 * every pixel written, and every address window set. A window costs eleven
 * bus writes with a delay each, so a draw made of single-pixel windows is
 * dominated by them; px / win shows which kind a draw is.
 */
#include <stdint.h>

typedef enum {
    DS_TIME_FULL = 0,   /* time view, full repaint                         */
    DS_TIME_LIVE,       /* time view, live-band compositor                 */
    DS_FFT,             /* FFT view (scope_render)                         */
    DS_SPLIT,
    DS_WATERFALL,
    DS_XY,
    DS_STRIP,           /* the throttled measurement-strip refresh         */
    DS_REDRAW_ALL,      /* DCMD_REDRAW_ALL: clear + bars + the mode screen */
    DS_FFT_MATH,        /* inside fft/split: input prep + fft_process()    */
    DS_FFT_COLS,        /* inside fft/split: the column pass               */
    DS_COUNT
} drawstat_kind_t;

typedef struct {
    uint32_t n;
    uint32_t last_us;
    uint32_t max_us;
    uint64_t sum_us;
    uint64_t px;        /* pixels written, summed over n                    */
    uint64_t win;       /* address windows set, summed over n               */
    uint64_t away_us;   /* switched out to other tasks, summed over n       */
} drawstat_t;

typedef struct {
    uint32_t cyc;
    uint32_t px;
    uint32_t win;
    uint32_t away;      /* g_away_cyc at begin                              */
} drawstat_mark_t;

void drawstat_begin(drawstat_mark_t *m);
void drawstat_end(drawstat_kind_t k, const drawstat_mark_t *m);
void drawstat_reset(void);
const drawstat_t *drawstat_get(drawstat_kind_t k);
const char *drawstat_name(drawstat_kind_t k);

/* FreeRTOS traceTASK_SWITCHED_OUT / _IN, with pxCurrentTCB. Run in PendSV;
 * they only compare a pointer unless the task is the one being timed. */
uint32_t drawstat_away_cycles_since(const drawstat_mark_t *m);
/* The task whose switches are counted; main.c names the display task. */
void drawstat_watch(void *task);
void *drawstat_watched(void);
void drawstat_task_out(void *tcb);
void drawstat_task_in(void *tcb);

#endif
