/*
 * OpenScope 2C53T - auto power-off timer (see auto_off.h)
 */

#include "auto_off.h"

#include <stddef.h>

/* The list config.h has documented for the field since v3. */
static const uint8_t k_options[] = { 0u, 5u, 10u, 15u, 30u, 60u };
static const char *const k_labels[] = {
    "Off", "5 min", "10 min", "15 min", "30 min", "60 min",
};
#define OPTION_COUNT  ((uint8_t)(sizeof k_options / sizeof k_options[0]))

static uint8_t  s_mins = AUTO_OFF_DEFAULT_MINS;
static uint32_t s_last_ms;       /* last activity; 0 = boot, which is activity too */

static uint8_t index_of(uint8_t mins)
{
    for (uint8_t i = 0; i < OPTION_COUNT; i++) {
        if (k_options[i] == mins) return i;
    }
    return OPTION_COUNT;
}

uint8_t auto_off_mins(void)          { return s_mins; }
uint8_t auto_off_option_count(void)  { return OPTION_COUNT; }
uint8_t auto_off_index(void)         { return index_of(s_mins); }

uint8_t auto_off_option(uint8_t idx)
{
    return (idx < OPTION_COUNT) ? k_options[idx] : AUTO_OFF_DEFAULT_MINS;
}

void auto_off_set_mins(uint8_t mins)
{
    s_mins = (index_of(mins) < OPTION_COUNT) ? mins : AUTO_OFF_DEFAULT_MINS;
}

void auto_off_step(int dir)
{
    int i = (int)index_of(s_mins) + (dir < 0 ? -1 : 1);
    if (i < 0) i = OPTION_COUNT - 1;
    if (i >= OPTION_COUNT) i = 0;
    s_mins = k_options[i];
}

const char *auto_off_label(void)
{
    uint8_t i = index_of(s_mins);
    return (i < OPTION_COUNT) ? k_labels[i] : "?";
}

/* Idle time after which the unit powers off, in ms; 0 = never. */
static uint32_t timeout_ms(void)
{
    return (uint32_t)s_mins * 60000u;
}

auto_off_verdict_t auto_off_check(uint32_t now_ms, bool paused,
                                  uint32_t *remaining_ms)
{
    const uint32_t limit = timeout_ms();
    if (paused) s_last_ms = now_ms;            /* unplugging starts a full interval */

    const uint32_t idle = now_ms - s_last_ms;  /* unsigned: wraps correctly */
    const uint32_t left = (limit == 0u || idle >= limit) ? 0u : limit - idle;
    if (remaining_ms) *remaining_ms = left;

    if (limit == 0u || paused) return AUTO_OFF_RUN;
    if (left == 0u)            return AUTO_OFF_NOW;
    if (left <= AUTO_OFF_WARN_MS) return AUTO_OFF_WARN;
    return AUTO_OFF_RUN;
}

bool auto_off_kick(uint32_t now_ms)
{
    const uint32_t limit = timeout_ms();
    const uint32_t idle  = now_ms - s_last_ms;
    /* Expired-but-not-yet-acted counts as warning too: the countdown is on
     * screen until the input task powers off. */
    const bool warning = (limit != 0u) &&
                         (idle >= limit || limit - idle <= AUTO_OFF_WARN_MS);
    s_last_ms = now_ms;
    return warning;
}
