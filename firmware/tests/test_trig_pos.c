/* Trigger position arithmetic (src/dsp/trig_pos.c). Run: make test-trig-pos */
#include <stdio.h>
#include <string.h>
#include "trig_pos.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("  FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void)
{
    /* The window the screen needs is always inside the record. */
    for (int32_t tx = trig_pos_clamp(-1000000, true); tx <= trig_pos_clamp(1000000, true); tx++) {
        const uint16_t n = trig_pos_samples_after(tx);
        const int32_t start = (1024 - (int32_t)n) - tx;
        CHECK(start >= 0 && start <= 1024 - 320, "tx %d: n %u, window starts at %d", (int)tx, n, (int)start);
        CHECK((n & 1u) == 0 && n >= 16, "tx %d: n %u", (int)tx, n);
        if (tx >= 8 && tx <= 312) CHECK(n == 512, "tx %d on screen: n %u", (int)tx, n);
        if (fails > 5) return 1;
    }
    /* Stock's range: 16 columns a press, stopping at the screen's edges. */
    int32_t t = 160; int k = 0;
    while (trig_pos_step(t, +1, false) != t) { int32_t u = trig_pos_step(t, +1, false); CHECK(u - t == 16 || u == 312, "%d -> %d", (int)t, (int)u); t = u; k++; }
    CHECK(t == 312 && k == 10, "right end %d after %d", (int)t, k);
    /* Wide: out and back over the same stops, both ways; few enough presses. */
    for (int dir = -1; dir <= 1; dir += 2) {
        int32_t stops[200]; int n = 0; stops[0] = 160;
        while (n < 199 && trig_pos_step(stops[n], dir, true) != stops[n]) { stops[n + 1] = trig_pos_step(stops[n], dir, true); n++; }
        CHECK(stops[n] == 160 + (dir > 0 ? TRIG_POS_D_BEFORE : -TRIG_POS_D_AFTER), "end %d", (int)stops[n]);
        CHECK(n < 60, "%d presses to the end", n);
        int32_t x = stops[n];
        for (int i = n - 1; i >= 0; i--) { x = trig_pos_step(x, -dir, true); CHECK(x == stops[i], "back: %d, not %d", (int)x, (int)stops[i]); }
        printf("  dir %+d: %d presses to the end\n", dir, n);
    }
    /* Off the screen the time is kept across rates and back; on it, the column. */
    CHECK(trig_pos_at_rate(40, 2500.f, 125000.f) == 40, "on-screen column moved");
    CHECK(trig_pos_at_rate(-240, 2500.f, 125000.f) == 160 - 400 * 50, "400 at 2.5k is 20000 at 125k, got %d", (int)trig_pos_at_rate(-240, 2500.f, 125000.f));
    CHECK(trig_pos_at_rate(-240, 125000.f, 2500.f) == 152, "zoomed out: %d", (int)trig_pos_at_rate(-240, 125000.f, 2500.f));
    CHECK(trig_pos_at_rate(-240, 2500.f, 2.5e8f) == 160 - TRIG_POS_D_AFTER, "clamps after");
    CHECK(trig_pos_at_rate(560, 2500.f, 2.5e8f) == 160 + TRIG_POS_D_BEFORE, "clamps before");
    CHECK(trig_pos_at_rate(-240, 0.f, 125000.f) == -240, "unknown rate");
    /* Labels. */
    static const struct { int32_t tx; float s; const char *want; } L[] = {
        { 160, 8e-6f, "Trigger centred" }, { 144, 8e-6f, "128us after trigger" },
        { -1120, 8e-5f, "102ms after trigger" }, { 176, 8e-5f, "1.28ms before trigger" },
        { -57184, 4e-4f, "22.94s after trigger" }, { 1008, 4e-4f, "339ms before trigger" },
        { -57184, 0.f, "57344 smp after trigger" }, { 1008, 0.f, "848 smp before trigger" } };
    for (unsigned i = 0; i < sizeof L / sizeof L[0]; i++) {
        char b[24]; trig_pos_label(L[i].tx, L[i].s, b, sizeof b);
        CHECK(strcmp(b, L[i].want) == 0, "label \"%s\", want \"%s\"", b, L[i].want);
    }
    for (int32_t tx = -57184; tx <= 1008; tx += 7)
        for (float s = 4e-9f; s < 3.f; s *= 2.3f) {
            char b[64]; trig_pos_label(tx, s, b, sizeof b);
            CHECK(strlen(b) < 24, "\"%s\" does not fit", b);
            if (fails > 5) return 1;
        }
    printf("trig_pos: %s\n", fails ? "FAILED" : "all passed");
    return fails != 0;
}
