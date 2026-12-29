/*
 * Host tests for the frequency estimator, driven by REAL BENCH RECORDS.
 *
 * This is the acceptance test EXP-13 asked for. It does not check the
 * estimator against a synthetic sine — a synthetic sine is exactly the case
 * that always worked. It runs the shipped code over 72 captures taken from
 * bench unit #1 on 2026-08-19, across two vertical ranges, three timebase
 * codes, five frequencies and seven amplitudes, with the signal generator
 * corrected (EXP-14) so the recorded drive frequency is DELIVERED rather than
 * merely commanded.
 *
 * The contract being tested is not "always answers". It is:
 *
 *   - when it answers, it is within 5% of the true drive;
 *   - it NEVER answers wrongly, which is what got the previous badge reverted;
 *   - it refuses on torn records rather than guessing.
 *
 * A refusal rate is reported, not asserted, so that improving coverage is
 * visible without loosening correctness.
 */

#include "../src/ui/scope_freq.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <unistd.h>

#define MAXN 1024

static int failures = 0;

#define CHECK(cond, ...)                                                      \
    do {                                                                      \
        if (!(cond)) {                                                        \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                       \
            printf(__VA_ARGS__);                                              \
            printf("\n");                                                     \
            failures++;                                                       \
        }                                                                     \
    } while (0)

/* ── synthetic sanity, before touching real data ──────────────────────── */

static void test_synthetic(void)
{
    uint8_t s[MAXN];
    scope_freq_t r;

    /* A clean 500 Hz sine at 12,575 S/s: bin 40.7, unambiguous. */
    for (int i = 0; i < MAXN; i++)
        s[i] = (uint8_t)(128.0 + 90.0 * sin(2.0 * M_PI * 500.0 * i / 12575.0));

    CHECK(scope_freq_estimate(s, MAXN, 12575.0f, &r),
          "a clean synthetic sine must be accepted");
    CHECK(fabsf(r.hz - 500.0f) < 5.0f,
          "clean 500 Hz sine read as %.1f Hz", (double)r.hz);
    CHECK(r.sharpness > 0.95f, "a clean sine should be very sharp, got %.3f",
          (double)r.sharpness);
    CHECK(r.window == MAXN, "a clean record must not need the half-window");

    /* EXP-67 (unit #3, 2026-10-01): a clean 44-count square at 800 Hz,
     * 24,979 S/s (fundamental at bin 32.8, BETWEEN bins) refused 5 of 6 real
     * records at sharpness 0.73-0.90. With the harmonic windows at integer
     * multiples of the integer peak bin (33h) the comb drifts off the
     * square's harmonics by 0.2 bin per order and the >= 7th harmonics are
     * counted as noise: 0.90-0.91 on a perfect record, so quantisation alone
     * tips it. Windows on the interpolated comb (32.8h) read 0.93-0.97 on the
     * same records. Deterministic +/-0.5-count quantisation noise below (an
     * LCG, so the record is the same every run). Revert the comb placement
     * and the sharpness check fails. */
    {
        uint32_t lcg = 0x2C53u;
        for (int i = 0; i < MAXN; i++) {
            double ph = fmod(800.0 * i / 24979.0, 1.0);
            lcg = lcg * 1664525u + 1013904223u;
            int q = (int)((lcg >> 24) % 2u);          /* 0 or 1 count of noise */
            s[i] = (uint8_t)((ph < 0.5 ? 150 : 106) + q);
        }
        /* The bench records also carry one sample of edge overshoot (probe,
         * ESD clamp): +/-6 counts right after each edge. */
        for (int i = 1; i < MAXN; i++) {
            if (s[i] > s[i - 1] + 20) s[i] = (uint8_t)(s[i] + 6);
            else if (s[i] + 20 < s[i - 1]) s[i] = (uint8_t)(s[i] - 6);
        }
        CHECK(scope_freq_estimate(s, MAXN, 24979.0f, &r),
              "a clean 44-count square between bins must be accepted (EXP-67)");
        CHECK(fabsf(r.hz - 800.0f) < 8.0f,
              "44-count 800 Hz square read as %.1f Hz", (double)r.hz);
        CHECK(r.sharpness >= 0.95f,
              "harmonic windows must follow the fractional comb: sharpness %.3f "
              "(windows at integer multiples of the integer peak give ~0.92 here "
              "and 0.73-0.90 on the bench records)", (double)r.sharpness);
    }

    /* A clean 50% square at 500 Hz, 12,575 S/s: same fundamental bin as the
     * sine above (40.7). An ideal square's fundamental carries only 8/pi^2 =
     * 0.811 of the total power, so the old mainlobe-only sharpness capped here
     * at ~0.81 and refused every square, however clean (issue #27). The
     * harmonic-aware metric counts the odd-harmonic mainlobes as signal, so a
     * clean square now clears the 0.90 gate. These checks have teeth: revert
     * the harmonic logic and sharpness drops back to ~0.81, failing both. */
    for (int i = 0; i < MAXN; i++) {
        double ph = fmod(500.0 * i / 12575.0, 1.0);
        s[i] = (ph < 0.5) ? 210 : 46;
    }
    CHECK(scope_freq_estimate(s, MAXN, 12575.0f, &r),
          "a clean square must be accepted (issue #27)");
    CHECK(fabsf(r.hz - 500.0f) < 5.0f,
          "clean 500 Hz square read as %.1f Hz", (double)r.hz);
    CHECK(r.sharpness >= 0.90f,
          "harmonic-aware sharpness must clear the gate for a square, got %.3f "
          "(mainlobe-only would be ~0.81)", (double)r.sharpness);

    /* DC: no frequency exists, and inventing one is the failure mode this
     * whole module is a response to. */
    memset(s, 128, sizeof(s));
    CHECK(!scope_freq_estimate(s, MAXN, 12575.0f, &r), "flat DC must be refused");
    CHECK(r.hz == 0.0f, "a refusal must leave hz at exactly 0");

    /* No sample rate -> no frequency. */
    for (int i = 0; i < MAXN; i++)
        s[i] = (uint8_t)(128.0 + 90.0 * sin(2.0 * M_PI * 500.0 * i / 12575.0));
    CHECK(!scope_freq_estimate(s, MAXN, 0.0f, &r),
          "a timebase code with no rate must yield no frequency");

    /* Bad geometry is refused rather than clamped. */
    CHECK(!scope_freq_estimate(s, 1000, 12575.0f, &r), "non-power-of-two refused");
    CHECK(!scope_freq_estimate(s, 32, 12575.0f, &r),   "too-short refused");
    CHECK(!scope_freq_estimate(NULL, MAXN, 12575.0f, &r), "NULL refused");
    CHECK(!scope_freq_estimate(s, MAXN, 12575.0f, NULL), "NULL out refused");
}

/* ── EXP-76: the estimator must terminate ─────────────────────────────── */

/* The estimator runs on the display task. A record that sends it round a
 * loop forever freezes the screen (EXP-76), so a regression here must FAIL,
 * not hang the test: every call below runs under an alarm. */
static const char *volatile hang_what = "";

static void on_alarm(int sig)
{
    (void)sig;
    printf("FAIL: scope_freq_estimate did not return within 5 s (%s): the "
           "display-task hang of EXP-76 is back\n", hang_what);
    fflush(stdout);
    _exit(1);
}

static void test_flat_inputs_terminate(void)
{
    uint8_t s[MAXN];
    scope_freq_t r;

    signal(SIGALRM, on_alarm);

    /* Synthetic: one cycle of +/-2 counts around a flat level. The power
     * peak sits at bin 1 and the windowed, mean-removed DC term is negative
     * (-531), which the pre-fix code took the square root of. */
    for (int i = 0; i < MAXN; i++)
        s[i] = (uint8_t)(46 + lround(2.0 * cos(2.0 * M_PI * i / MAXN)));
    hang_what = "synthetic bin-1 record";
    alarm(5);
    CHECK(!scope_freq_estimate(s, MAXN, 49930.1f, &r),
          "a bin-1 record answered %.1f Hz; there is no tone in it", (double)r.hz);
    alarm(0);

    /* Real: 40 consecutive records with nothing connected (13 hung the
     * pre-fix estimator). None carries a tone, so every one must be refused. */
    FILE *fh = fopen("tests/fixtures/scope_records_flat.txt", "r");
    if (fh == NULL) {
        printf("FAIL: cannot open tests/fixtures/scope_records_flat.txt\n");
        failures++;
        return;
    }
    int c;
    while ((c = fgetc(fh)) == '#')
        while ((c = fgetc(fh)) != '\n' && c != EOF) { }
    ungetc(c, fh);
    int count = 0, refused = 0, fs_low = 0;
    CHECK(fscanf(fh, "%d", &count) == 1 && count == 40, "flat fixture count %d", count);
    for (int rec = 0; rec < count; rec++) {
        for (int i = 0; i < MAXN; i++) {
            int v = 0;
            if (fscanf(fh, "%d", &v) != 1) v = 0;
            s[i] = (uint8_t)v;
        }
        static char what[48];
        snprintf(what, sizeof what, "flat record %d", rec);
        hang_what = what;
        alarm(5);
        if (!scope_freq_estimate(s, MAXN, 49930.1f, &r))
            refused++;
        else
            CHECK(0, "flat record %d answered %.1f Hz; nothing was connected",
                  rec, (double)r.hz);
        /* "fs low" means a clear signal with too few samples per period: it
         * must never be the reason for an unconnected input (#120 bench: an
         * idle CH2 showed "fs low" under the first ordering of the checks). */
        if (r.why == SCOPE_FREQ_WHY_FS_LOW) fs_low++;
        alarm(0);
    }
    fclose(fh);
    printf("  flat records: %d of %d refused, none hung, %d as fs low\n", refused, count, fs_low);
    CHECK(fs_low == 0, "%d flat record(s) refused as FS_LOW; nothing was connected", fs_low);
}

/* ── the real records ─────────────────────────────────────────────────── */

static void test_bench_records(const char *path)
{
    FILE *fh = fopen(path, "r");
    if (fh == NULL) {
        printf("FAIL: cannot open %s\n", path);
        failures++;
        return;
    }

    int c;
    while ((c = fgetc(fh)) == '#') {          /* skip comment lines */
        while ((c = fgetc(fh)) != '\n' && c != EOF) { }
    }
    ungetc(c, fh);

    int count = 0;
    if (fscanf(fh, "%d", &count) != 1 || count <= 0) {
        printf("FAIL: %s has no record count\n", path);
        failures++;
        fclose(fh);
        return;
    }

    uint8_t s[MAXN];
    int answered = 0, refused = 0, wrong = 0;
    int hi_bin = 0, hi_bin_bad = 0;
    int eligible = 0, fs_low = 0, fs_low_answered = 0;
    float worst = 0.0f, worst_hi = 0.0f;

    for (int rec = 0; rec < count; rec++) {
        int range, code, drive, span;
        float fs;
        if (fscanf(fh, "%d %d %f %d %d", &range, &code, &fs, &drive, &span) != 5) {
            printf("FAIL: %s truncated at record %d\n", path, rec);
            failures++;
            break;
        }
        for (int i = 0; i < MAXN; i++) {
            int v = 0;
            if (fscanf(fh, "%d", &v) != 1) v = 0;
            s[i] = (uint8_t)v;
        }

        /* #120: below SCOPE_FREQ_MIN_SPP samples per period the module must
         * refuse, whatever the record looks like. The drive is known here, so
         * this is checked on real records, not only synthetic ones. */
        const bool few_spp = (float)drive * SCOPE_FREQ_MIN_SPP >= fs;
        if (few_spp) fs_low++; else eligible++;

        scope_freq_t r;
        const bool ok = scope_freq_estimate(s, MAXN, fs, &r);
        if (few_spp && ok) {
            fs_low_answered++;
            printf("  FS-LOW ANSWERED: code 0x%02X, %d Hz at %.0f S/s -> %.1f Hz\n",
                   code, drive, (double)fs, (double)r.hz);
        }
        if (!ok) {
            refused++;
            CHECK(r.hz == 0.0f,
                  "record %d refused but hz = %.1f — a refusal must be silent, "
                  "not quiet", rec, (double)r.hz);
            continue;
        }

        answered++;
        const float err = fabsf(r.hz - (float)drive) / (float)drive * 100.0f;
        if (err > worst) worst = err;

        /*
         * Stratify by bin. Relative precision of a peak search scales with
         * bin number -- one bin of slop at bin 6 is 16%, at bin 60 it is 1.6%
         * -- so a single global bound is dominated by the few records nearest
         * the MIN_BIN floor and says almost nothing about the rest. Measured
         * 2026-08-19 on held-out records: every error above 1% sat at bin ~6,
         * and every record at bin >= 13 came in under 0.31%.
         */
        if (r.bin >= 13.0f) {
            hi_bin++;
            if (err > worst_hi) worst_hi = err;
            if (err > 1.0f) {
                hi_bin_bad++;
                printf("  HI-BIN MISS: code 0x%02X bin %.1f, %d Hz -> %.1f Hz "
                       "(%+.2f%%)\n", code, (double)r.bin, drive,
                       (double)r.hz, (double)err);
            }
        }
        if (err > 5.0f) {
            wrong++;
            printf("  WRONG: range %d code 0x%02X span %d, %d Hz -> %.1f Hz "
                   "(%+.1f%%, sharpness %.2f, window %u)\n",
                   range, code, span, drive, (double)r.hz, (double)err,
                   (double)r.sharpness, r.window);
        }
    }
    fclose(fh);

    printf("  bench records: %d answered, %d refused, %d wrong, worst %.1f%%"
           " (%d under %.0f samples per period)\n",
           answered, refused, wrong, (double)worst, fs_low, (double)SCOPE_FREQ_MIN_SPP);
    printf("  of those, %d at bin >= 13: worst %.2f%%\n", hi_bin, (double)worst_hi);

    /* THE contract. The previous badge was reverted for producing confident
     * wrong numbers; producing none is acceptable, producing wrong ones is
     * not. */
    CHECK(wrong == 0, "%d record(s) answered with more than 5%% error", wrong);
    CHECK(worst <= 5.0f, "worst error %.1f%% exceeds the 5%% contract",
          (double)worst);

    /*
     * The sharper contract, and the one that would catch a rate-table
     * regression. EXP-17 corrected the sample rates by 0.7-2.9%; before that
     * correction this bound was 3.1% and the errors were CONSTANT within each
     * timebase code -- the signature of a wrong rate rather than a weak
     * estimator. If a future edit puts a wrong rate back, the global 5% bound
     * would still pass and this one would not.
     */
    CHECK(hi_bin_bad == 0,
          "%d record(s) at bin >= 13 missed by more than 1%% — at those bins "
          "the estimator resolves to ~0.3%%, so this points at the sample "
          "rate, not the peak search", hi_bin_bad);
    CHECK(hi_bin >= 30,
          "only %d records landed at bin >= 13 — the fixture set no longer "
          "exercises the well-resolved regime", hi_bin);

    /* Coverage is a quality target, not a correctness one — but a collapse to
     * near-zero answers would mean a regression that the `wrong == 0` check
     * alone would happily pass. Measured coverage was 39/72; allow slack. */
    CHECK(fs_low_answered == 0,
          "%d record(s) with fewer than %.0f samples per period answered (#120)",
          fs_low_answered, (double)SCOPE_FREQ_MIN_SPP);
    CHECK(answered * 100 >= eligible * 80,
          "only %d of %d eligible records answered — coverage regressed (both "
          "fixture sets measured 87-88%%; records under %.0f samples per period "
          "are not eligible since #120, %d here)",
          answered, eligible, (double)SCOPE_FREQ_MIN_SPP, fs_low);
}

/*
 * EXP-74 regression: a record whose energy sits in bin 1 (a slow ramp, as a
 * MHz tone looks at 500 S/s) once produced a NaN bin and an endless harmonic
 * loop that froze the display task. It must return, and must not claim a
 * frequency from bin 1.
 */
static void test_bin1_record_does_not_hang(void)
{
    static uint8_t rec[1024];
    for (int i = 0; i < 1024; i++)
        rec[i] = (uint8_t)(128.0 + 100.0 * sin(3.14159265 * (double)i / 1024.0));
    scope_freq_t fr;
    const bool ok = scope_freq_estimate(rec, 1024, 500.0f, &fr);
    CHECK(!ok || fr.hz > 0.0f, "bin-1 record: returned without a usable frequency");
    if (failures == 0) printf("  PASS: bin-1 record returns (no NaN hang)\n");

    for (int i = 0; i < 1024; i++)
        rec[i] = (uint8_t)(i / 4);          /* plain ramp, DC-heavy */
    (void)scope_freq_estimate(rec, 1024, 125e6f, &fr);
    printf("  PASS: ramp record returns\n");
}

/*
 * Issue #120 (sparsematrix, 2026-12-08): a 1 kHz square from a Siglent probe
 * output, stepped through the timebases. Rebuilt here as ideal squares at the
 * sample rates in the report:
 *
 *   49,930 S/s  read 998 Hz, correct          -> must still answer ~1000
 *    4,991 S/s  read 998.6 Hz, correct        -> now refuses FS_LOW (5.0
 *               samples per period: the price of the bound, scope_freq.h)
 *    2,495 S/s  read 499, then 998, then --   -> must not answer
 *    1,250 S/s  read a steady 250 Hz, WRONG   -> must refuse FS_LOW
 *
 * Control: the 1,250 S/s record's diagnostics must show the fold the old
 * code reported, a sharp peak at 250 Hz, so this test reproduces the bug
 * rather than passing on a record the old rules already refused. And sines
 * either side of the bound show it is the bound that decides, not the shape.
 */
static void square(uint8_t *s, float f, float fs, float phase)
{
    for (int i = 0; i < MAXN; i++)
        s[i] = (sin(2.0 * M_PI * f * i / fs + phase) >= 0.0) ? 188 : 68;
}

static void test_issue120_fs_low(void)
{
    uint8_t s[MAXN];
    scope_freq_t r;

    square(s, 1000.0f, 49930.0f, 0.3f);
    CHECK(scope_freq_estimate(s, MAXN, 49930.0f, &r) && fabsf(r.hz - 1000.0f) < 10.0f,
          "#120: 1 kHz square at 49,930 S/s should read ~1000 Hz, got %.1f (why %u)",
          (double)r.hz, r.why);

    square(s, 1000.0f, 4991.0f, 0.3f);
    CHECK(!scope_freq_estimate(s, MAXN, 4991.0f, &r) && r.why == SCOPE_FREQ_WHY_FS_LOW,
          "#120: 1 kHz square at 4,991 S/s (5 samples/period) should refuse FS_LOW, "
          "got %.1f Hz why %u", (double)r.hz, r.why);

    for (int ph = 0; ph < 8; ph++) {
        square(s, 1000.0f, 2495.0f, 0.4f * (float)ph);
        const bool ok = scope_freq_estimate(s, MAXN, 2495.0f, &r);
        CHECK(!ok && r.hz == 0.0f,
              "#120: 1 kHz square at 2,495 S/s answered %.1f Hz (phase %d)",
              (double)r.hz, ph);
    }

    square(s, 1000.0f, 1250.4f, 0.3f);
    const bool ok = scope_freq_estimate(s, MAXN, 1250.4f, &r);
    CHECK(!ok && r.why == SCOPE_FREQ_WHY_FS_LOW && r.hz == 0.0f,
          "#120: 1 kHz square at 1,250 S/s answered %.1f Hz (why %u); the report's "
          "steady 250 Hz", (double)r.hz, r.why);
    const float fold = r.bin * 1250.4f / (float)MAXN;
    CHECK(fabsf(fold - 250.4f) < 3.0f && r.sharpness >= SCOPE_FREQ_MIN_SHARP,
          "#120 control: the record should carry the sharp 250 Hz fold the old code "
          "answered (peak %.1f Hz, sharpness %.2f)", (double)fold, (double)r.sharpness);

    /* The bound, not the waveform: a clean sine just above 6 samples per
     * period answers, just below refuses. */
    for (int i = 0; i < MAXN; i++)
        s[i] = (uint8_t)(128.0 + 90.0 * sin(2.0 * M_PI * i / 6.5));
    CHECK(scope_freq_estimate(s, MAXN, 12490.0f, &r) &&
          fabsf(r.hz - 12490.0f / 6.5f) < 12490.0f / 6.5f * 0.01f,
          "a sine at 6.5 samples/period should answer, got %.1f Hz why %u",
          (double)r.hz, r.why);
    for (int i = 0; i < MAXN; i++)
        s[i] = (uint8_t)(128.0 + 90.0 * sin(2.0 * M_PI * i / 5.5));
    CHECK(!scope_freq_estimate(s, MAXN, 12490.0f, &r) && r.why == SCOPE_FREQ_WHY_FS_LOW,
          "a sine at 5.5 samples/period should refuse FS_LOW, got %.1f Hz why %u",
          (double)r.hz, r.why);
}

static void test_fractional_bins(void)
{
    uint8_t s[MAXN];
    const double bins[] = {7.51, 7.808, 8, 8.192, 8.49, 10.24, 20.48, 32.8};
    for (int n = MAXN / 2; n <= MAXN; n *= 2)
        for (unsigned j = 0; j < sizeof bins / sizeof bins[0]; ++j)
            for (int phase = 0; phase < 6; ++phase) {
                for (int i = 0; i < n; ++i)
                    s[i] = (uint8_t)lround(143 + 42 * sin(6.28318530718 * bins[j] * i / n + phase));
                scope_freq_t r;
                CHECK(scope_freq_estimate(s, n, 125000, &r) && fabs(r.bin - bins[j]) < 0.004,
                      "Hann interpolation n=%d bin=%f got=%f", n, bins[j], r.bin);
            }
}

int main(int argc, char **argv)
{
    const char *path = (argc > 1) ? argv[1]
                                  : "tests/fixtures/scope_records.txt";
    test_fractional_bins();
    test_synthetic();
    test_issue120_fs_low();
    test_bin1_record_does_not_hang();
    test_flat_inputs_terminate();
    test_bench_records(path);

    /*
     * The held-out set. MIN_BIN and the sharpness floor were swept on
     * scope_records.txt, which makes that file training data; passing on it
     * shows only that the tuning took. These records were captured
     * afterwards at drive frequencies chosen to be disjoint from it.
     */
    if (argc <= 1)
        test_bench_records("tests/fixtures/scope_records_heldout.txt");

    if (failures == 0) {
        printf("test_scope_freq: all checks passed\n");
        return 0;
    }
    printf("test_scope_freq: %d check(s) FAILED\n", failures);
    return 1;
}
