/* The vertical zero from the factory page (src/dsp/scope_zero.c).
 * Run: make test-scope-zero
 *
 * The page here is synthetic: distinct round values per channel and range,
 * so a read from the wrong offset, half or range shows up as a wrong number
 * rather than a plausible one. Per-device dumps stay out of the repo. */
#include <stdio.h>
#include <string.h>
#include "scope_zero.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("  FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint8_t page[4096];

static void put(uint32_t off, uint16_t ch1, uint16_t ch2)
{
    page[off] = (uint8_t)ch1; page[off + 1] = (uint8_t)(ch1 >> 8);
    page[off + 2] = (uint8_t)ch2; page[off + 3] = (uint8_t)(ch2 >> 8);
}

static uint16_t B(int ch, int r) { return (uint16_t)(1600 + 10 * r + 100 * ch); }
static uint16_t U(int ch, int r) { return (uint16_t)(3200 + 10 * r + 100 * ch - 2 * r); }

int main(void)
{
    memset(page, 0xFF, sizeof page);
    for (int r = 0; r < 10; r++) {
        put(SCOPE_ZERO_BASE_OFF + 4u * (uint32_t)r, B(0, r), B(1, r));
        put(SCOPE_ZERO_UPPER_OFF + 4u * (uint32_t)r, U(0, r), U(1, r));
    }
    uint16_t c = 0;
    /* Stock's formula: level -100 = base, +100 = upper, 0 = midpoint. */
    for (int ch = 0; ch < 2; ch++)
        for (int r = 0; r < 10; r++) {
            const int b = B(ch, r), u = U(ch, r);
            CHECK(scope_zero_level_code(page, (uint8_t)ch, (uint8_t)r, -100, &c) && c == b, "ch%d r%d -100: %u", ch, r, c);
            CHECK(scope_zero_level_code(page, (uint8_t)ch, (uint8_t)r, 100, &c) && c == u, "ch%d r%d +100: %u", ch, r, c);
            CHECK(scope_zero_level_code(page, (uint8_t)ch, (uint8_t)r, 0, &c) && c == (b + u + 1) / 2, "ch%d r%d 0: %u", ch, r, c);
            /* The zero: 0.64 of the way up (level +28). */
            const int want = b + ((u - b) * 128 + 100) / 200;
            CHECK(scope_zero_code(page, (uint8_t)ch, (uint8_t)r, &c) && c == want, "ch%d r%d zero %u, want %d", ch, r, c, want);
        }
    /* Unit #1 bank 0, range 6 CH1 (2026-12-29): base 1619, upper 3206. The
     * formula gives 2635; the 0 V servo found 2631. */
    put(SCOPE_ZERO_BASE_OFF + 24, 1619, 1702); put(SCOPE_ZERO_UPPER_OFF + 24, 3206, 3287);
    CHECK(scope_zero_code(page, 0, 6, &c) && c == 2635, "unit #1 r6 CH1 %u, want 2635", c);
    CHECK(scope_zero_code(page, 1, 6, &c) && c == 2716, "unit #1 r6 CH2 %u, want 2716", c);
    /* Clamped level. */
    CHECK(scope_zero_level_code(page, 0, 6, 500, &c) && c == 3206, "level clamps high: %u", c);
    /* Refusals leave the code alone. */
    uint8_t erased[4096]; memset(erased, 0xFF, sizeof erased);
    c = 1234;
    CHECK(!scope_zero_code(erased, 0, 6, &c) && c == 1234, "erased page must refuse");
    uint8_t zero[4096]; memset(zero, 0, sizeof zero);
    CHECK(!scope_zero_code(zero, 1, 6, &c) && c == 1234, "zeroed page must refuse");
    put(SCOPE_ZERO_BASE_OFF + 8, 3000, 3000); put(SCOPE_ZERO_UPPER_OFF + 8, 1600, 1600);
    CHECK(!scope_zero_code(page, 0, 2, &c), "reversed pair must refuse");
    put(SCOPE_ZERO_BASE_OFF + 8, 1600, 1600); put(SCOPE_ZERO_UPPER_OFF + 8, 1900, 1900);
    CHECK(!scope_zero_code(page, 0, 2, &c), "a 300-code span is not calibration");
    CHECK(!scope_zero_code(page, 2, 6, &c) && !scope_zero_code(page, 0, 10, &c) && !scope_zero_code(NULL, 0, 6, &c),
          "bad channel, range or page must refuse");
    /* Negative control: the old byte-0x025 parse (withdrawn 2026-08-17) of
     * the same page must not pass for calibration. */
    CHECK(!scope_zero_code(page + 1, 0, 6, &c) || c != 2635, "a one-byte shift still read 2635");
    printf("scope_zero: %s\n", fails ? "FAILED" : "all passed");
    return fails != 0;
}
