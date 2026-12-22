/*
 * Alternator ripple: what one record of the battery voltage says about the
 * alternator's diodes. No hardware, no screen, no large buffers: it takes
 * samples from any ADC. The screen is ui/alternator_ui.c.
 *
 * A three-phase alternator with six good diodes gives six equal pulses per
 * electrical turn, so its ripple is one strong line plus weak harmonics. With
 * a diode open, two of the six are missing: the ripple is larger and repeats
 * once per turn, and its power spreads over many lines. Two numbers follow:
 *
 *   size    RMS of the ripple. The published limits are AC-voltmeter readings
 *           on the battery, so RMS and not peak-to-peak: Fluke gives 50 mV or
 *           less as desirable at idle with load, and 0.30 to 0.50 V as the
 *           fault range.
 *   purity  the share of the ripple's power in its strongest line.
 *
 * What it can NOT see: a whole phase missing gives large pulses that are all
 * alike, so only the size tells. And size depends on engine speed, load and
 * battery, so a verdict is a hint where to look, not a diagnosis.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ALTERNATOR_TEST_H
#define ALTERNATOR_TEST_H

#include <stdint.h>

#define ALT_RMS_LOW_V      0.050f   /* up to here: desirable (Fluke)           */
#define ALT_RMS_FAULT_V    0.300f   /* from here: the fault range (Fluke)      */
#define ALT_PURITY_EVEN    0.75f    /* from here: the pulses are alike. Chosen
                                     * from rectifier models, see the tests    */
#define ALT_SHAPE_MIN_PP   8.0f     /* counts; smaller, and noise makes the shape */
#define ALT_F_MIN_HZ       85.0f    /* slower than this is load changes, not ripple */

typedef enum {
    ALT_SHAPE_UNKNOWN = 0,          /* too small, or no line found */
    ALT_SHAPE_EVEN,
    ALT_SHAPE_UNEVEN,
} alt_shape_t;

typedef enum {
    ALT_NO_RIPPLE = 0,              /* nothing to judge: engine off?   */
    ALT_NORMAL,
    ALT_RAISED,                     /* between the two limits, even    */
    ALT_UNEVEN,                     /* a diode or a winding            */
    ALT_HIGH,                       /* in the fault range, even        */
} alt_verdict_t;

typedef struct {
    float       rms_v;
    float       pp_v;               /* single-sample spikes left out   */
    float       hz;                 /* strongest line; 0 if none       */
    float       purity;             /* 0..1                            */
    alt_shape_t shape;
} alt_ripple_t;

/* s: n samples in ADC counts, any offset; n 256..2048, one unbroken piece of
 * signal (a join in it reads as uneven ripple). About n*n/2 multiply-adds. */
void alternator_ripple(const int16_t *s, uint16_t n, float sample_rate,
                       float volts_per_count, alt_ripple_t *out);

alt_verdict_t alternator_verdict(const alt_ripple_t *r);

#endif
