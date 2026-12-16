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

void drawstat_begin(drawstat_mark_t *m)
{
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
