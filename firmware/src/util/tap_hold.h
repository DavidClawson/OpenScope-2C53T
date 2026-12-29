/*
 * tap_hold: one key that means two things, a tap and a hold (MENU, #146).
 *
 * Fed one sample per key-scan tick (500 Hz, button_scan.c). A press must last
 * TAP_HOLD_CONFIRM ticks to count at all (the same 140 ms debounce every key
 * has). If it reaches TAP_HOLD_HOLD ticks it is a HOLD, reported then, while
 * the key is still down, so the screen changes without letting go. Otherwise
 * it is a TAP, reported on release. A release only counts after
 * TAP_HOLD_RELEASE up samples in a row, so a contact glitch in the middle of
 * a hold is not a tap.
 *
 * The cost of the two meanings: a tap acts on release, not on press.
 * Pure logic: tests/test_tap_hold.c.
 */
#ifndef TAP_HOLD_H
#define TAP_HOLD_H

#include <stdbool.h>
#include <stdint.h>

#define TAP_HOLD_CONFIRM  70u    /* 140 ms: as DEBOUNCE_CONFIRM in button_scan.c */
#define TAP_HOLD_HOLD     400u   /* 800 ms */
#define TAP_HOLD_RELEASE  10u    /*  20 ms of up samples */

typedef enum { TAP_HOLD_NONE = 0, TAP_HOLD_TAP, TAP_HOLD_HELD } tap_hold_event_t;

typedef struct {
    uint16_t down;   /* ticks down in this press (saturates) */
    uint16_t up;     /* up ticks in a row since the press */
    bool     held;   /* HOLD already reported for this press */
} tap_hold_t;

static inline tap_hold_event_t tap_hold_step(tap_hold_t *s, bool pressed)
{
    if (pressed) {
        s->up = 0;
        if (s->down < 0xFFFFu) s->down++;
        if (s->down == TAP_HOLD_HOLD && !s->held) {
            s->held = true;
            return TAP_HOLD_HELD;
        }
        return TAP_HOLD_NONE;
    }
    if (s->down == 0) return TAP_HOLD_NONE;          /* idle */
    if (++s->up < TAP_HOLD_RELEASE) return TAP_HOLD_NONE;
    const bool tap = s->down >= TAP_HOLD_CONFIRM && !s->held;
    s->down = 0; s->up = 0; s->held = false;
    return tap ? TAP_HOLD_TAP : TAP_HOLD_NONE;
}

#endif
