/* Host test for src/dsp/acq_force.h: when AUTO asks for a record. */
#include <stdio.h>
#include "acq_force.h"

static int checks, fails;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

int main(void)
{
    static const float rates[] = { 125e6f, 62.5e6f, 25e6f, 12.5e6f, 5e6f, 2.5e6f, 1.25e6f, 5e5f, 2.5e5f,
                                   1.25e5f, 5e4f, 2.5e4f, 1.25e4f, 5e3f, 2.5e3f, 1250.f, 500.f };
    static const int ns[] = { 16, 512, 1008, 1024, 3000, 57856 };
    for (unsigned r = 0; r < sizeof rates / sizeof rates[0]; r++)
        for (unsigned k = 0; k < sizeof ns / sizeof ns[0]; k++) {
            const float fs = rates[r];
            const int n = ns[k];
            const float pre = n < 1024 ? (1024 - n) / fs * 1000.f : 0.f;
            const uint32_t slow = acq_force_wait_ms(fs, n, false, 0), quick = acq_force_wait_ms(fs, n, true, 0);
            CHECK(quick >= pre + 30.f, "%g S/s n=%d: free run waits only %u ms", fs, n, quick);
            CHECK(slow >= pre + 550.f && slow > quick, "%g S/s n=%d: waits %u ms, %u in free run", fs, n, slow, quick);
            CHECK(slow <= pre + 1000.f + 1024.f / fs * 1000.f + 2.f, "%g S/s n=%d: waits %u ms", fs, n, slow);
            CHECK(acq_force_record_ms(fs, n) > (n > 1024 ? 1024 : n) / fs * 1000.f, "%g S/s n=%d: polled before the record is whole", fs, n);
            CHECK(acq_force_wait_ms(fs, n, true, 700) >= pre + 700.f, "the override counts from the pre-trigger fill");
        }
    /* In free run the trigger is armed for 30 of every ~33 ms, so one that
     * returns is caught, and the trace still moves. */
    CHECK(acq_force_wait_ms(125e6f, 512, true, 0) + acq_force_record_ms(125e6f, 512) <= 35, "free run slower than 28 records a second");
    CHECK(acq_force_wait_ms(0.f, 512, false, 0) > 550, "an unknown rate still gets a wait");
    CHECK(acq_fill_ms(0, 1e6f) == 0 && acq_fill_ms(-500, 1e6f) == 0, "nothing to fill takes no time");
    printf("test_acq_force: %d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}
