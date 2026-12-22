/*
 * Lend the scope to another screen.
 *
 * An application screen (alternator ripple is the first) needs its own range,
 * coupling and timebase, and must not cost the user theirs. scope_lend() sets
 * the scope up as asked, scope_return() puts the user's settings back, and in
 * between settings_store saves the user's settings, not the borrowed ones
 * (scope_state_user() in scope_state.h).
 *
 * Call all of these from the display task only. Each register write parks the
 * acquisition task first, so a lend can take a few tens of milliseconds.
 */
#ifndef SCOPE_LOAN_H
#define SCOPE_LOAN_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t ch;                 /* 1 or 2 */
    uint8_t vdiv;               /* range index, scope_cal.h */
    uint8_t coupling;           /* coupling_t */
    uint8_t timebase;           /* scope_timebase.h */
} scope_loan_t;

bool scope_lend(const scope_loan_t *want);   /* false: a setting didn't take */
bool scope_loan_range(uint8_t ch, uint8_t vdiv);
bool scope_loan_level(int32_t q4);           /* trig_level.h */
bool scope_return(void);                     /* false: try again            */

#endif
