/*
 * OpenScope 2C53T - auto power-off timer
 *
 * Powers the instrument off after a set time without a key press, with a
 * 30 s warning first. The timing decision lives here and is pure (no RTOS, no
 * hardware), so it is host-tested (tests/test_auto_off.c). The warning
 * overlay and the power-off itself are the input task's
 * (input_auto_off_service() in tasks/input_handler.c).
 *
 * What counts as activity: a key press, a key injected over the shell or the
 * emulator, and a remote write (remote_ops.c). All three arrive through the
 * input queue, so the input task kicks the timer in one place.
 *
 * While the caller says "paused" (the input task passes "USB is enumerated
 * by a host": a bench or remote-control session) the timer never expires and
 * is held at a fresh start, so unplugging gives a full interval rather than
 * an immediate power-off.
 *
 * The setting is the config record's auto_shutdown_mins, which existed (and
 * defaulted to 30) long before anything obeyed it. Values outside the option
 * list snap to the default rather than to Off, so a damaged record cannot
 * quietly disable the battery saver.
 */

#ifndef AUTO_OFF_H
#define AUTO_OFF_H

#include <stdbool.h>
#include <stdint.h>

#define AUTO_OFF_DEFAULT_MINS  30u
#define AUTO_OFF_WARN_MS       30000u   /* warning shown for the last 30 s */

typedef enum {
    AUTO_OFF_RUN  = 0,   /* nothing to do                                  */
    AUTO_OFF_WARN = 1,   /* inside the warning window: show the countdown  */
    AUTO_OFF_NOW  = 2,   /* the interval has run out: power off            */
} auto_off_verdict_t;

/* The setting. 0 = Off. */
uint8_t     auto_off_mins(void);
void        auto_off_set_mins(uint8_t mins);   /* snaps to the option list */
void        auto_off_step(int dir);            /* next / previous option, wraps */
const char *auto_off_label(void);              /* "Off", "5 min", ... "60 min" */

/* Option list, for tests and the remote surface. */
uint8_t     auto_off_option_count(void);
uint8_t     auto_off_option(uint8_t idx);
uint8_t     auto_off_index(void);              /* index of the current setting */

/* Activity. Returns true if the timer was inside the warning window, i.e.
 * this kick cancelled a warning on screen (the caller swallows that key). */
bool        auto_off_kick(uint32_t now_ms);

/* Where the timer stands. remaining_ms (optional) gets the time left until
 * the power-off; it is only meaningful for WARN. Wraps safely across the
 * 32-bit millisecond counter. */
auto_off_verdict_t auto_off_check(uint32_t now_ms, bool paused,
                                  uint32_t *remaining_ms);

#endif /* AUTO_OFF_H */
