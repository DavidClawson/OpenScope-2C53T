/* Alternator ripple (src/modules/alternator_test.c) on a model of the real
 * thing: the largest voltage between any two of three phases, with a diode or
 * a phase taken away. Run: make test-alternator */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include "alternator_test.h"

#define N   1023
#define FS  25000.0f
static int run, failed;
#define CHECK(c, ...) do { run++; if (!(c)) { failed++; printf("  FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

typedef enum { GOOD, OPEN_HI, OPEN_LO, PHASE_GONE } fault_t;
static int16_t rec[N];

static double rectifier(double turn, fault_t f, double unbalance)
{
    double v[3], best = 0;
    for (int i = 0; i < 3; i++) v[i] = sin(2 * M_PI * (turn - i / 3.0));
    if (f == PHASE_GONE) return fabs(v[0] - v[1]);
    v[0] *= 1 + unbalance;
    for (int h = f == OPEN_HI ? 1 : 0; h < 3; h++)
        for (int l = f == OPEN_LO ? 1 : 0; l < 3; l++)
            if (v[h] - v[l] > best) best = v[h] - v[l];
    return best;
}

static double noise(void)
{
    double s = 0;
    for (int i = 0; i < 12; i++) s += rand() / (double)RAND_MAX;
    return s - 6;
}

/* pp counts peak to peak round code 100, through one RC low-pass at fc. */
static void make(fault_t f, double hz, double pp, double fc, double unbalance, double sigma)
{
    static double y[N];
    const int over = 8;
    const double dt = 1.0 / (FS * over), al = fc > 0 ? 1 - exp(-2 * M_PI * fc * dt) : 1;
    const double ph = rand() / (double)RAND_MAX;
    double z = rectifier(ph, f, unbalance), lo = 1e9, hi = -1e9;
    for (int i = -4000; i < N * over; i++) {
        z += al * (rectifier(ph + hz * i * dt + 100, f, unbalance) - z);
        if (i >= 0 && i % over == 0) {
            y[i / over] = z;
            if (z < lo) lo = z;
            if (z > hi) hi = z;
        }
    }
    for (int i = 0; i < N; i++)
        rec[i] = (int16_t)lround(100 + pp * ((y[i] - lo) / (hi - lo) - 0.5) + sigma * noise());
}

static alt_ripple_t analyse(float vpc)
{
    alt_ripple_t r;
    alternator_ripple(rec, N, FS, vpc, &r);
    return r;
}

int main(void)
{
    srand(1);
    /* Shape, over engine speed, ripple size, smoothing and a 1% unbalance. */
    int wrong[4] = { 0 }, cases[4] = { 0 }, far = 0;
    for (int f = GOOD; f <= PHASE_GONE; f++)
        for (double hz = 100; hz <= 1000; hz *= 1.03)
            for (int c = 0; c < 8; c++) {
                make((fault_t)f, hz, c & 1 ? 60 : 12, c & 2 ? 3000 : 0, c & 4 ? 0.01 : 0, 0.6);
                const alt_ripple_t r = analyse(0.004f);
                const bool uneven = f == OPEN_HI || f == OPEN_LO;
                cases[f]++;
                wrong[f] += r.shape != (uneven ? ALT_SHAPE_UNEVEN : ALT_SHAPE_EVEN);
                const double line = f == GOOD ? 6 * hz : 2 * hz;
                if (!uneven && fabs(r.hz - line) > 0.01 * line + 3) far++;
            }
    for (int f = 0; f < 4; f++) CHECK(wrong[f] == 0, "fault %d: %d of %d shapes wrong", f, wrong[f], cases[f]);
    CHECK(far == 0, "%d frequencies off", far);

    /* Size: a sine's RMS is known. */
    for (int i = 0; i < N; i++) rec[i] = (int16_t)lround(100 + 80 * sin(2 * M_PI * 1200 * i / FS));
    alt_ripple_t r = analyse(0.004f);
    CHECK(fabsf(r.rms_v - 0.2263f) < 0.002f, "rms %f", (double)r.rms_v);
    CHECK(fabsf(r.pp_v - 0.64f) < 0.02f, "pp %f", (double)r.pp_v);
    CHECK(r.purity > 0.99f && r.shape == ALT_SHAPE_EVEN, "sine purity %f", (double)r.purity);

    /* One spike is not ripple. */
    rec[500] = 227;
    CHECK(fabsf(analyse(0.004f).pp_v - 0.64f) < 0.02f, "a spike counted as ripple");

    /* Engine off: noise and a flat line are nothing to judge. */
    make(GOOD, 200, 0, 0, 0, 0.6);
    r = analyse(0.002f);
    CHECK(alternator_verdict(&r) == ALT_NO_RIPPLE, "noise: verdict %d", alternator_verdict(&r));
    for (int i = 0; i < N; i++) rec[i] = 100;
    r = analyse(0.002f);
    CHECK(alternator_verdict(&r) == ALT_NO_RIPPLE && r.hz == 0.0f, "flat line");

    /* Verdicts, by size. */
    make(GOOD, 200, 80, 0, 0, 0.6);
    r = analyse(0.001f); CHECK(alternator_verdict(&r) == ALT_NORMAL, "24 mV rms");
    r = analyse(0.004f); CHECK(alternator_verdict(&r) == ALT_RAISED, "0.1 V rms");
    r = analyse(0.02f);  CHECK(alternator_verdict(&r) == ALT_HIGH, "0.5 V rms");
    make(OPEN_HI, 200, 80, 0, 0, 0.6);
    r = analyse(0.004f); CHECK(alternator_verdict(&r) == ALT_UNEVEN, "open diode");

    /* KNOWN LIMIT, so nobody reads more into "even" than it says: a phase that
     * supplies nothing gives large pulses that are all alike. */
    make(PHASE_GONE, 200, 80, 0, 0, 0.6);
    r = analyse(0.004f);
    CHECK(alternator_verdict(&r) != ALT_UNEVEN, "a missing phase now reads as uneven: update the docs");

    /* Bad arguments say nothing rather than something. */
    alternator_ripple(rec, 100, FS, 0.004f, &r); CHECK(r.rms_v == 0 && r.shape == 0, "short record");
    alternator_ripple(rec, N, 0, 0.004f, &r);    CHECK(r.rms_v == 0, "no sample rate");
    alternator_ripple(rec, N, FS, 0, &r);        CHECK(r.rms_v == 0, "no scale");

    printf("test_alternator: %d checks, %d failed\n", run, failed);
    return failed != 0;
}
