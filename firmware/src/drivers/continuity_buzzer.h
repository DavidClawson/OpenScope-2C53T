/*
 * OpenScope 2C53T - continuity buzzer drive.
 *
 * The buzzer is on PB9, a TMR11_CH1 tone as stock drives it (buzzer_pwm.c, #94).
 * The beep follows the meter SoC's BUZ tone on PC3, counted by EXINT3 as stock
 * does, so it starts within a few ms of contact; the decoded reading can mute
 * it above the user's threshold (continuity_veto.h) and is the fallback when
 * no tone has been seen. See continuity_buzzer.c and EXP-93.
 */
#ifndef CONTINUITY_BUZZER_H
#define CONTINUITY_BUZZER_H

#include <stdbool.h>
#include <stdint.h>

void continuity_buzzer_init(void);
void continuity_buzzer_create_task(void);
void continuity_buzzer_force_ms(uint32_t duration_ms);
void continuity_buzzer_snapshot(bool *task_started, bool *active,
                                uint32_t *start_count,
                                uint32_t *create_fail_count);

/* The continuity tone (default 2.7 kHz, 40 %; stock is 2 kHz). RAM only. */
void continuity_buzzer_tone_set(uint32_t hz, uint32_t duty_pct);
void continuity_buzzer_tone_get(uint32_t *hz, uint32_t *duty_pct);

#endif /* CONTINUITY_BUZZER_H */
