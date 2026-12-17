/*
 * OpenScope 2C53T - buzzer tone from TMR11 CH1 on PB9.
 *
 * Stock drives the piezo the same way: TMR11 CH1, a 2 kHz tone, the duty as
 * the volume (0..40 %), and the meter beep at 40 % (docs/re/
 * system_map_corrections.md section 7; #71 thread). Before this the
 * continuity beep toggled PB9 from a 1 ms task, a 500 Hz square.
 *
 * The counter runs at 1 MHz, so a pitch is exact to 1 us of period:
 * 2000 Hz is a period of 500 counts. Duty 0 (or pitch 0) is silence with
 * the pin held LOW, the same idle level as the old GPIO drive.
 */
#ifndef BUZZER_PWM_H
#define BUZZER_PWM_H

#include <stdint.h>

#define BUZZER_HZ_MIN   20u
#define BUZZER_HZ_MAX   20000u
#define BUZZER_DUTY_MAX 50u     /* a square; past 50 % a piezo gets no louder */

void buzzer_pwm_init(void);

/* Start (or retune) a tone. hz is clamped to BUZZER_HZ_MIN..MAX, duty_pct to
 * 0..BUZZER_DUTY_MAX. hz == 0 or duty_pct == 0 silences. */
void buzzer_pwm_set(uint32_t hz, uint32_t duty_pct);
void buzzer_pwm_off(void);

/* What is in force now: the pitch actually set (after clamping and rounding
 * to whole microseconds) and the duty, both 0 when silent. */
void buzzer_pwm_get(uint32_t *hz, uint32_t *duty_pct);

#endif /* BUZZER_PWM_H */
