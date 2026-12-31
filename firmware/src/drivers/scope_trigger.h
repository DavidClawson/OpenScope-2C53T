/*
 * OpenScope 2C53T - Scope Trigger Comparator DAC
 *
 * Faithful reimplementation of the CH1 trigger-comparator DAC path from stock
 * gpio_mux_portc_porte (FUN_080018a4). Stock computes a 12-bit DAC code from a
 * per-range calibration table and the user trigger level, writes it to
 * DAC1_DHR12R1 (0x40007408) and pulses the software trigger (0x40007404 |= 1).
 * The DAC1 output appears on PA4 — directly scopeable, so this path is
 * bench-verifiable WITHOUT a working FPGA/scope acquisition chain.
 *
 * Stock formula (divisor constant = 200.0f, extracted from the V1.2.0 image at
 * 0x08001a54): dac = ((upper - base) / 200.0) * (level + 100) + base
 *   - upper[range], base[range] : per-range cal entries (uint16)
 *   - level : trigger level, [-100 .. +100]  (level+100 -> [0..200])
 *
 * NOTE on cal data: the factory per-range cal is unrecoverable on our units
 * (MCU saved_config @0x08006000 overwritten; W25Q holds no cal — see
 * analysis_v120/w25q128_flash_map_2026-06-13.md). The table below is a
 * documented PLACEHOLDER (full-scale linear). The CODE PATH (formula + register
 * writes) is faithful and verifiable; the cal DATA is a TODO pending a
 * regenerated calibration once the scope acquisition path works.
 *
 * The signal generator is DAC2/PA5 (dac_output.c), so both can run at once. They
 * share the DAC control register: each writes only its own half.
 */
#ifndef SCOPE_TRIGGER_H
#define SCOPE_TRIGGER_H

#include <stdint.h>
#include <stdbool.h>

/* Configure DAC1 (PA4) for single-value software-triggered output. Idempotent. */
void scope_trigger_dac_init(void);

/* Pure formula (no side effects) — testable in isolation. Returns 12-bit code. */
uint16_t scope_trigger_dac_compute(int range, int level);

/* Faithful path: compute(range, level) then write DAC1 + software trigger. */
void scope_trigger_dac_set(int range, int level);

/* Direct 12-bit write to DAC1 + software trigger (hardware-path verification). */
void scope_trigger_dac_raw(uint16_t code);

/* Last value written to DAC1_DHR12R1 (for the debug shell echo). */
uint16_t scope_trigger_dac_last(void);

/* ── CH2 trigger reference: TMR13 CH1 PWM-DAC (ripcord contract 38) ──────────
 * CH2's comparator reference is NOT a DAC channel — it's a PWM-DAC on TMR13
 * channel 1, output on PA6 (TMR13_CH1, tmr13_mux=0 default — no remap). Stock
 * computes the compare value (TMR13_C1DT @ 0x40001C34) with the SAME cal formula
 * as DAC1 (gpio_mux_porta_portb / FUN_08008A58 Part 2), so the value path reuses
 * scope_trigger_dac_compute(). Stock's TMR13 config, decoded from master_init
 * (flash 0x0802B0FE..0x0802B34E): DIV(PSC)=0, PR(ARR)=4094 (0xFFE), CM1 OCM=PWM
 * (0b111), CCTRL C1EN|C1P, CTRL1 CEN. Our firmware never programmed TMR13, which
 * is why CH2 was predicted dead. This mirrors the DAC1 CH1 bring-up.
 *
 * ⚠ PA6 was "Unknown" in HARDWARE_PINOUT — identifying it as TMR13_CH1 is a new
 * inference to CONFIRM on the bench (it was also loosely called an analog-frontend
 * pin). Behind FPGA_CH2_TRIGGER; opt-in, layered onto the warm-handoff build. */
void scope_trigger_ch2_init(void);
void scope_trigger_ch2_raw(uint16_t code);   /* write TMR13_C1DT (0..4095 duty) */
void scope_trigger_ch2_set(int range, int level);
uint16_t scope_trigger_ch2_last(void);

/* The vertical zero (src/dsp/scope_zero.h): arm CH1's DAC1 (ch 0) or CH2's
 * TMR13 (ch 1) so 0 V sits on the centre line of `range`, from the factory
 * page, else the fixed boot values below. Returns the code written. */
#define SCOPE_ZERO_FALLBACK_CH1  2048u
#define SCOPE_ZERO_FALLBACK_CH2  2544u
uint16_t scope_zero_arm(uint8_t ch, uint8_t range);
/* Whether the last scope_zero_arm() on ch came from the page. */
bool scope_zero_from_page(uint8_t ch);
/* Vertical position (#146): where the NEXT scope_zero_arm() puts 0 V,
 * SCOPE_ZERO_RECORD + p (scope_zero.h; clamped to its limits). Only the page
 * can move the zero, so without one the arm ignores it and uses the fixed
 * values. fpga_apply_vpos() is the one caller that sets it; this module only
 * keeps it, so a range change re-arms at the same position. */
void scope_zero_set_pos(uint8_t ch, int p);
int  scope_zero_pos(uint8_t ch);

#endif /* SCOPE_TRIGGER_H */
