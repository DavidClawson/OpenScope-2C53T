/*
 * trig_edge_classify(): the MCU-side trigger edge filter (EXP-55 follow-up).
 *
 * [1] real records (EXP-55/56, unit #1): never wrong, and classifies most.
 * [2] negative control: the same records with the level moved off the signal
 *     must come back UNKNOWN -- a classifier that ignores the level would pass
 *     [1] and still be wrong about what triggered.
 * [3] synthetic sweep, sines and squares from 0.2 to 31 periods per record,
 *     both edges, random rotation: never wrong; integer periods (seam
 *     invisible by construction) must be refused, not guessed.
 * [7] what happens to a record of the other edge (trig_edge_show_wrong_edge):
 *     the rule, and a simulated AUTO loop in which every record is the other
 *     edge, with the old rule (always drop) as the negative control. The old
 *     rule is modelled here (drop, fallback counted from the last handover),
 *     not the old fpga.c code called, and nothing on the host exercises the
 *     fpga.c wiring (the hook, the free-run commit, the counters): that part
 *     is checked on hardware only.
 */
#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include "trig_edge.h"
#include "fixtures/trig_edge_records.h"

static int fails = 0;
#define CHECK(cond, ...) do { if (cond) { printf("  PASS: "); } else { printf("  FAIL: "); fails++; } \
                              printf(__VA_ARGS__); printf("\n"); } while (0)

static int label_of(trig_edge_class_t c)
{
    return c == TRIG_EDGE_CLASS_RISING ? 1 : c == TRIG_EDGE_CLASS_FALLING ? -1 : 0;
}

static uint32_t lcg = 12345u;
static double urand(void) { lcg = lcg * 1664525u + 1013904223u; return (lcg >> 8) / 16777216.0; }

static uint32_t last_rot;
static void synth(uint8_t *rec, double periods, int want, int square, double amp)
{
    const double pi = 3.14159265358979;
    double per = 1024.0 / periods;
    double ph = -2.0 * pi * 512.0 / per + (want > 0 ? 0.0 : pi) + (urand() - 0.5) * 0.1;
    uint32_t rot = (uint32_t)(urand() * 1024.0) & 1023u;
    last_rot = rot;
    for (int n = 0; n < 1024; n++) {
        double b = sin(2.0 * pi * n / per + ph);
        if (square) b = tanh(8.0 * b);
        double v = 128.0 + amp * b + (urand() - 0.5) * 4.0;
        if (v < 0) v = 0;
        if (v > 227) v = 227;
        rec[(n + rot) & 1023u] = (uint8_t)(v + 0.5);
    }
}

int main(void)
{
    printf("[1] real records, unit #1 (EXP-55/56)\n");
    int ok = 0, wrong = 0, unk = 0;
    for (unsigned i = 0; i < EDGE_FIXTURE_N; i++) {
        int g = label_of(trig_edge_classify(EDGE_FIXTURES[i].rec, EDGE_FIXTURES[i].crossing));
        if (g == 0) unk++;
        else if (g == EDGE_FIXTURES[i].label) ok++;
        else { wrong++; printf("    wrong: %s\n", EDGE_FIXTURES[i].name); }
    }
    CHECK(wrong == 0, "%u records: %d correct, %d wrong, %d unknown", (unsigned)EDGE_FIXTURE_N, ok, wrong, unk);
    CHECK(ok * 10 >= (int)EDGE_FIXTURE_N * 8, "classifies >= 80%% of real records (%d/%u)", ok, (unsigned)EDGE_FIXTURE_N);

    printf("[2] negative control: level moved off the signal\n");
    int classified = 0;
    for (unsigned i = 0; i < EDGE_FIXTURE_N; i++)
        if (trig_edge_classify(EDGE_FIXTURES[i].rec, EDGE_FIXTURES[i].crossing + 150) != TRIG_EDGE_CLASS_UNKNOWN)
            classified++;
    CHECK(classified == 0, "no record classified at a level it never crosses (%d)", classified);

    printf("[3] synthetic sweep\n");
    static const double frac[] = { 0.2, 0.3, 0.4, 0.7, 1.3, 1.8, 2.7, 4.4, 6.6, 9.1, 15.6, 31.3 };
    int s_ok = 0, s_wrong = 0, s_unk = 0;
    uint8_t rec[1024];
    for (int sq = 0; sq < 2; sq++)
        for (unsigned f = 0; f < sizeof frac / sizeof frac[0]; f++)
            for (int i = 0; i < 100; i++) {
                int want = (i & 1) ? -1 : 1;
                synth(rec, frac[f], want, sq, 25.0 + urand() * 35.0);
                int g = label_of(trig_edge_classify(rec, 128));
                if (g == 0) s_unk++; else if (g == want) s_ok++; else s_wrong++;
            }
    CHECK(s_wrong == 0, "2400 fractional-period records: %d correct, %d wrong, %d unknown", s_ok, s_wrong, s_unk);
    CHECK(s_ok >= 1800, "classifies >= 75%% of them (%d)", s_ok);
    int int_classified = 0;
    for (int i = 0; i < 200; i++) {
        synth(rec, (double)(1 + (i % 8)), (i & 1) ? -1 : 1, i & 2, 40.0);
        if (trig_edge_classify(rec, 128) != TRIG_EDGE_CLASS_UNKNOWN) int_classified++;
    }
    CHECK(int_classified == 0, "integer periods (seam invisible) refused, not guessed (%d classified)", int_classified);

    printf("[4] seam finder recovers the rotation (un-rotation, dev plan 2.3)\n");
    int found = 0, exact = 0, off = 0;
    for (int sq = 0; sq < 2; sq++)
        for (unsigned f = 0; f < sizeof frac / sizeof frac[0]; f++)
            for (int i = 0; i < 50; i++) {
                synth(rec, frac[f], (i & 1) ? -1 : 1, sq, 25.0 + urand() * 35.0);
                uint32_t k = 9999u;
                if (!trig_edge_find_seam(rec, &k)) continue;
                found++;
                /* synth() writes sample n at (n + rot): the oldest sample
                 * (n = 0) sits at index rot. */
                if (k == last_rot) exact++; else { off++; if (off <= 3) printf("    k %u vs rot %u (periods %.1f)\n", (unsigned)k, (unsigned)last_rot, frac[f]); }
            }
    CHECK(off == 0, "every confident seam is the true rotation (%d found, %d exact, %d off)", found, exact, off);
    CHECK(found >= 900, "finds the seam on >= 75%% of 1200 fractional-period records (%d)", found);

    /* M67: records our own bitstream delivers in time order (oldest at 0). */
    printf("[4b] known start index (trig_edge_classify_at)\n");
    {
        int same = 0, n_known = 0, sq_ok = 0, wrong_k = 0;
        static uint8_t ord[1024];
        for (unsigned i = 0; i < EDGE_FIXTURE_N; i++) {
            uint32_t k = 0;
            if (!trig_edge_find_seam(EDGE_FIXTURES[i].rec, &k)) continue;
            for (uint32_t j = 0; j < 1024u; j++) ord[j] = EDGE_FIXTURES[i].rec[(j + k) & 1023u];
            n_known++;
            if (trig_edge_classify_at(ord, 0, EDGE_FIXTURES[i].crossing) ==
                trig_edge_classify(EDGE_FIXTURES[i].rec, EDGE_FIXTURES[i].crossing)) same++;
        }
        CHECK(n_known >= 40 && same == n_known, "ordered real records classify as their rotated form (%d/%d)", same, n_known);
        for (int up = 0; up < 2; up++) {             /* one clean step at the trigger */
            for (int j = 0; j < 1024; j++) ord[j] = ((j >= 512) == (up != 0)) ? 180 : 60;
            trig_edge_class_t want = up ? TRIG_EDGE_CLASS_RISING : TRIG_EDGE_CLASS_FALLING;
            if (trig_edge_classify_at(ord, 0, 128) == want) sq_ok++;
            if (trig_edge_classify(ord, 128) == want) wrong_k++;
        }
        CHECK(sq_ok == 2, "a single step at the trigger: both directions right (%d/2)", sq_ok);
        CHECK(wrong_k < 2, "control: the seam search gets that step wrong or refuses (%d/2 right)", wrong_k);
    }

    printf("[5] seam by linear prediction (fast periodic records)\n");
    static const double fast[] = { 0.3, 1.3, 4.4, 9.1, 16.5, 31.3, 41.3, 60.6, 82.6 };
    int l_exact = 0, l_late = 0, l_early = 0, l_off = 0, l_ref = 0, v_found = 0, any_found = 0;
    int v_refused = 0, rescued = 0, rescued_wrong = 0;
    for (int sq = 0; sq < 2; sq++)
        for (unsigned f = 0; f < sizeof fast / sizeof fast[0]; f++)
            for (int i = 0; i < 100; i++) {
                synth(rec, fast[f], (i & 1) ? -1 : 1, sq, 25.0 + urand() * 35.0);
                uint32_t k = 9999u;
                uint32_t kv;
                int vf = trig_edge_find_seam(rec, &kv);
                if (vf) v_found++;
                if (trig_edge_find_seam_any(rec, &k)) any_found++;
                if (!vf) {
                    uint32_t kl;
                    v_refused++;
                    if (trig_edge_find_seam_lpc(rec, &kl)) {
                        int dd = (int)((kl - last_rot + 1536u) & 1023u) - 512;
                        if (dd >= 0 && dd <= 2) rescued++; else rescued_wrong++;
                    }
                }
                if (!trig_edge_find_seam_lpc(rec, &k)) { l_ref++; continue; }
                int d = (int)((k - last_rot + 1536u) & 1023u) - 512;
                if (d == 0) l_exact++;
                else if (d > 0 && d <= 2) l_late++;
                else if (d < 0 && d >= -2) l_early++;
                else { l_off++; if (l_off <= 3) printf("    off by %d (periods %.1f, %s)\n", d, fast[f], sq ? "square" : "sine"); }
            }
    CHECK(l_off == 0 && l_early == 0, "1800 records: %d exact, %d late by 1-2, %d early, %d off, %d refused",
          l_exact, l_late, l_early, l_off, l_ref);
    CHECK(l_exact >= 9 * (l_exact + l_late) / 10, "at least 90%% of answers exact (%d of %d)", l_exact, l_exact + l_late);
    CHECK(rescued_wrong == 0 && rescued > 0,
          "where the value step refuses (%d records), prediction recovers %d and is never wrong (%d); combined finds %d vs %d",
          v_refused, rescued, rescued_wrong, any_found, v_found);
    int lpc_int = 0;
    for (int i = 0; i < 200; i++) {
        synth(rec, (double)(3 + (i % 20)), (i & 1) ? -1 : 1, i & 2, 40.0);
        uint32_t k;
        if (trig_edge_find_seam_lpc(rec, &k)) lpc_int++;
    }
    CHECK(lpc_int == 0, "integer periods (no seam in the circle) refused by prediction too (%d answered)", lpc_int);
    int agree = 0, both = 0;
    for (unsigned i = 0; i < EDGE_FIXTURE_N; i++) {
        uint32_t kv, kl;
        if (trig_edge_find_seam(EDGE_FIXTURES[i].rec, &kv) && trig_edge_find_seam_lpc(EDGE_FIXTURES[i].rec, &kl)) {
            both++;
            int d = (int)((kl - kv + 1536u) & 1023u) - 512;
            if (d >= 0 && d <= 2) agree++;
        }
    }
    CHECK(both == 0 || agree == both, "real records: prediction agrees with the value step where both answer (%d/%d)", agree, both);

    printf("[6] stray sample 0 (unit #1: 13/20 raw records at 201 Hz / 0x10)\n");
    int s_exact = 0, s_bad = 0, s_found = 0;
    for (int i = 0; i < 600; i++) {
        synth(rec, fast[1 + (i % 8)], (i & 1) ? -1 : 1, (i / 8) & 1, 25.0 + urand() * 35.0);
        if (last_rot < 4u || last_rot > 1020u) continue;          /* seam must not BE sample 0 */
        rec[0] = (uint8_t)(rec[1] + ((i & 2) ? 30 : -30));         /* a stray first sample */
        uint32_t k;
        if (!trig_edge_find_seam_any(rec, &k)) continue;
        s_found++;
        int d = (int)((k - last_rot + 1536u) & 1023u) - 512;
        if (d == 0) s_exact++; else s_bad++;
    }
    CHECK(s_bad == 0 && s_found >= 300, "with a stray sample 0: %d found, %d exact, %d wrong", s_found, s_exact, s_bad);

    printf("[7] a record of the other edge\n");
    CHECK(!trig_edge_show_wrong_edge(0, 5000, 250), "NORMAL/SINGLE: dropped, however long nothing came");
    CHECK(!trig_edge_show_wrong_edge(1, 249, 250), "AUTO inside its budget: dropped");
    CHECK(trig_edge_show_wrong_edge(1, 250, 250), "AUTO with nothing committed for a budget: shown");
    CHECK(!trig_edge_show_wrong_edge(1, -5, 250), "a negative interval (commit after the read) is not starvation");
    {
        /* Ticks wrap: last commit just before the wrap, read just after. */
        uint32_t commit = 0xFFFFFF00u, read = 0x00000100u;
        CHECK(trig_edge_show_wrong_edge(1, (int32_t)(read - commit), 250),
              "a wrapped tick counter: 512 ms since the commit is starvation");
    }
    {
        /* AUTO, every strobed record the other edge, one every 190 ms (the
         * FPGA's hold), budget 280 ms, 5 s. The old rule (drop, and the
         * free-run fallback counts from the last handover, which each drop
         * resets) commits nothing; the new one shows about one record per
         * budget. */
        const uint32_t budget = 280u, period = 190u;
        int commits_old = 0, commits_new = 0;
        uint32_t last_commit = 0u, last_handover = 0u;
        for (uint32_t t = period; t <= 5000u; t += period) {
            last_handover = t;                            /* a strobed record arrived */
            if (trig_edge_show_wrong_edge(1, (int32_t)(t - last_commit), budget)) {
                commits_new++;
                last_commit = t;
            }
            /* old rule: dropped; the fallback looks at t - last_handover = 0 */
            if ((int32_t)(t - last_handover) >= (int32_t)budget) commits_old++;
        }
        CHECK(commits_old == 0, "negative control, the old rule: %d commits in 5 s (AUTO frozen)", commits_old);
        CHECK(commits_new >= 10, "the new rule: %d commits in 5 s", commits_new);
    }

    printf("\n%s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
