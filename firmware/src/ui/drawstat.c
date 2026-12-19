#include "drawstat.h"
#include "lcd.h"
#ifndef HOST_TEST
#include "at32f403a_407.h"
#endif

static drawstat_t g_ds[DS_COUNT];

static const char *const g_names[DS_COUNT] = {
    "time-full", "time-live", "fft", "split", "waterfall", "xy", "strip", "redraw-all",
    " fft-math", " fft-cols",
};

static uint32_t cycles(void)
{
#ifdef HOST_TEST
    return 0u;
#else
    return DWT->CYCCNT;
#endif
}

/* The task being timed (the display task, set once at its creation), and
 * the cycles it has spent switched out since. Written from PendSV and read
 * by that task, which only reads it while running, so no switch is
 * half-recorded. Not set from drawstat_begin: the first version did that,
 * and the selftest showed a second caller steals the watch (EXP-97). */
static void *volatile g_watch;
static volatile uint32_t g_away_cyc;
static volatile uint32_t g_out_at;
static volatile uint8_t  g_out;

__attribute__((section(".text.fast.drawstat_out")))
void drawstat_task_out(void *tcb)
{
    if (tcb != 0 && tcb == g_watch) {
        g_out_at = cycles();
        g_out = 1u;
    }
}

__attribute__((section(".text.fast.drawstat_in")))
void drawstat_task_in(void *tcb)
{
    if (g_out && tcb == g_watch) {
        g_away_cyc += cycles() - g_out_at;
        g_out = 0u;
    }
}

void drawstat_watch(void *task)
{
    g_out = 0u;
    g_watch = task;
}

void *drawstat_watched(void)
{
    return g_watch;
}

void drawstat_begin(drawstat_mark_t *m)
{
    m->away = g_away_cyc;
    m->cyc = cycles();
    m->px  = lcd_stat_px;
    m->win = lcd_stat_win;
}

void drawstat_end(drawstat_kind_t k, const drawstat_mark_t *m)
{
    if ((unsigned)k >= DS_COUNT) return;
    const uint32_t us = (cycles() - m->cyc) / 240u;   /* 240 MHz */
    drawstat_t *s = &g_ds[k];
    s->n++;
    s->last_us = us;
    if (us > s->max_us) s->max_us = us;
    s->sum_us += us;
    s->px  += (uint32_t)(lcd_stat_px - m->px);
    s->win += (uint32_t)(lcd_stat_win - m->win);
    s->away_us += (g_away_cyc - m->away) / 240u;
}

uint32_t drawstat_away_cycles_since(const drawstat_mark_t *m)
{
    return g_away_cyc - m->away;
}

void drawstat_reset(void)
{
    for (unsigned i = 0; i < DS_COUNT; i++) {
        g_ds[i] = (drawstat_t){0};
    }
}

const drawstat_t *drawstat_get(drawstat_kind_t k)
{
    return ((unsigned)k < DS_COUNT) ? &g_ds[k] : &g_ds[0];
}

const char *drawstat_name(drawstat_kind_t k)
{
    return ((unsigned)k < DS_COUNT) ? g_names[k] : "?";
}
