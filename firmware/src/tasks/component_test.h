#ifndef COMPONENT_TEST_H
#define COMPONENT_TEST_H
#include <stdint.h>
#include <stdbool.h>

typedef enum {
    COMP_RESISTOR = 0,
    COMP_CAPACITOR,
    COMP_DIODE,
    COMP_CONTINUITY,
    COMP_COUNT
} component_type_t;

typedef enum {
    COMP_RESULT_PASS = 0,
    COMP_RESULT_FAIL,
    COMP_RESULT_OPEN,
    COMP_RESULT_SHORT,
    COMP_RESULT_MEASURING,
} comp_result_status_t;

typedef struct {
    component_type_t type;
    /* Resistor settings */
    float nominal_ohms;      /* Expected value */
    float tolerance_pct;     /* Tolerance band (1, 2, 5, 10, 20%) */
    /* Capacitor settings */
    float nominal_farads;    /* Expected capacitance */
    /* Diode settings */
    float max_vf;            /* Maximum forward voltage */
} comp_test_config_t;

typedef struct {
    comp_result_status_t status;
    component_type_t type;
    /* Measured values */
    float measured_ohms;     /* Resistor: measured resistance */
    float measured_farads;   /* Capacitor: measured capacitance */
    float measured_esr;      /* Capacitor: ESR in ohms */
    float measured_vf;       /* Diode: forward voltage */
    float deviation_pct;     /* How far from nominal (%) */
    bool  is_pass;           /* Within tolerance? */
} comp_test_result_t;

/* Family of a diode or an LED, named from its forward voltage and the
 * current that voltage was read at. A family is the band of voltages that
 * parts of that kind measured on a 2C53T (issue #135); the table and what
 * was measured are in component_test.c. A reading outside every band is
 * DIODE_FAMILY_UNKNOWN: nothing is named by being nearest. */
typedef enum {
    DIODE_FAMILY_UNKNOWN = 0,   /* outside every band; a short, open; a current out of range */
    DIODE_FAMILY_SCHOTTKY,      /* Schottky diode */
    DIODE_FAMILY_SILICON,       /* one silicon junction: a diode, a zener forward, a transistor's */
    DIODE_FAMILY_DOUBLE,        /* two silicon junctions in series */
    DIODE_FAMILY_LED_RED,       /* LED: red or yellow */
    DIODE_FAMILY_LED_BLUE,      /* LED: green, blue or white (a low zener in reverse reads here too) */
    DIODE_FAMILY_COUNT
} diode_family_t;

/* Currents the bands were measured between */
#define DIODE_FAMILY_MIN_AMPS 50e-6f
#define DIODE_FAMILY_MAX_AMPS 5e-3f

/* Volts a reading may be past a band's edge and still be of the family.
 * The parts at a band's edges are the parts it is made of, and in the
 * captures of 2026-12-14 behind the table one sweep going up and coming
 * down differ by 4 to 8 mV rms: with no margin, the next reading of an
 * edge part would be unknown as often as not. */
#define DIODE_BAND_MARGIN     0.02f

/* Initialize component tester */
void comp_test_init(void);

/* Set test configuration */
void comp_test_set_config(const comp_test_config_t *cfg);

/* Run a component test on sample data.
 * voltage_samples: ADC voltage across component
 * current_samples: ADC current through component (or derived)
 * For resistor: R = V/I from known test current
 * For capacitor: measure charge/discharge time constant
 * For diode: measure forward voltage drop */
void comp_test_measure(const int16_t *voltage_samples, const int16_t *current_samples,
                       uint16_t num_samples, float sample_rate,
                       comp_test_result_t *result);

/* Convenience: resistor pass/fail test */
bool comp_test_resistor(float measured_ohms, float nominal_ohms, float tolerance_pct);

/* Convenience: decode resistor color bands from value */
const char *comp_test_resistor_bands(float ohms);

/* Family of a diode from its forward voltage (volts, positive) and the
 * current it was read at (amperes). DIODE_FAMILY_UNKNOWN for a voltage
 * outside every measured band at that current, for one measure_diode()
 * calls a short or open, and for a current outside
 * DIODE_FAMILY_MIN_AMPS..DIODE_FAMILY_MAX_AMPS. Pure: no state, no hardware. */
diode_family_t comp_test_diode_family(float vf, float test_amps);

/* Short name of a family for the screen; "---" for DIODE_FAMILY_UNKNOWN */
const char *comp_test_diode_family_name(diode_family_t family);

/* Get config */
const comp_test_config_t *comp_test_get_config(void);

/* Cycle component type */
component_type_t comp_test_cycle_type(void);

#endif
