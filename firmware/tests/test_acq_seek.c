/* Host test for src/dsp/acq_seek.h: aiming the FPGA's level when AUTO has no trigger. */
#include <stdio.h>
#include <string.h>
#include "acq_seek.h"

static int checks, fails;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

int main(void)
{
    static uint8_t r[ACQ_RECORD_LEN];
    /* A square between every pair of levels: aimed strictly between them. */
    for (int lo = 0; lo <= 227; lo += 3)
        for (int hi = lo; hi <= 227; hi += 3) {
            for (int i = 0; i < ACQ_RECORD_LEN; i++) r[i] = (uint8_t)((i / 100) & 1 ? hi : lo);
            const int at = (int)acq_seek_code(r) - 28;
            if (hi - lo < ACQ_SEEK_SPAN) CHECK(at == -28, "%d..%d is flat, aimed at %d", lo, hi, at);
            else CHECK(at > lo && at < hi, "%d..%d aimed at %d", lo, hi, at);
        }
    memset(r, 50, sizeof r);
    r[ACQ_RECORD_LEN - 1] = 90;
    CHECK(acq_seek_code(r) == 70 + 28, "one sample of a pulse is enough to aim");

    static const float rates[] = { 125e6f, 50e6f, 25e6f, 12.5e6f, 5e6f, 2.5e6f, 1.25e6f, 5e5f, 2.5e5f,
                                   1.25e5f, 5e4f, 2.5e4f, 1.25e4f, 5e3f, 2.5e3f, 1250.f, 500.f };
    for (unsigned k = 0; k < sizeof rates / sizeof rates[0]; k++) {
        const float fs = rates[k], half = 512.f / fs * 1000.f;
        CHECK(acq_roll_sorts(fs) == (k >= 13), "%g S/s: sorted or aimed?", fs);
        CHECK(acq_seek_wait_ms(fs, true) >= 202.f + half + 30.f, "%g S/s: no time for the user's trigger", fs);
        /* 2 Hz: the next crossing of one slope is up to 500 ms after the FPGA can fire. */
        CHECK(acq_seek_wait_ms(fs, false) >= 202.f + half + 500.f, "%g S/s: a 2 Hz trigger is lost", fs);
        CHECK(acq_seek_limit_ms(fs) > half + 30.f, "%g S/s: gives up before the record is whole", fs);
        CHECK(acq_seek_stale_ms(fs) > half + 60.f, "%g S/s: a stale record gets through", fs);
    }
    CHECK(!acq_roll_sorts(0.f), "an unknown rate is not sorted");
    /* Above 5 kS/s at least 2 records a second, 3.5 at the fast end. */
    CHECK(!acq_seek_free_run(0) && !acq_seek_free_run(1), "one missed trigger starts the short waits");
    CHECK(acq_seek_free_run(2) && acq_seek_free_run(255), "no short waits once triggers have stopped");
    CHECK(acq_seek_wait_ms(125e6f, true) + 30u <= 1000u / 3u, "too slow at 125 MS/s");
    CHECK(acq_seek_wait_ms(12500.f, true) + acq_fill_ms(512, 12500.f) + 30u <= 500u, "too slow at 12.5 kS/s");
    printf("test_acq_seek: %d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}
