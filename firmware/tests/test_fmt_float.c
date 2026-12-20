/*
 * fmt_float.h: the meter's Min/Max, statistics and limits text. It used to
 * cut digits off instead of rounding. Every value the meter can show (a
 * reading has four or five digits) must come back as the text it came from.
 *
 * Build: make test-fmt-float
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fmt_float.h"

static unsigned checks, fails;

static void expect(float v, int dec, int size, const char *want)
{
    char *b = malloc((size_t)size);     /* exact size, so ASan sees an overrun */
    fmt_float(b, size, v, dec);
    checks++;
    if (strcmp(b, want)) {
        if (fails++ < 20) printf("FAIL %.9g to %d places in %d: \"%s\", want \"%s\"\n", (double)v, dec, size, b, want);
    }
    free(b);
}

int main(void)
{
    expect(5.008f, 3, 16, "5.008");         /* the one seen: was 5.007 */
    expect(9.9996f, 3, 16, "10.000");
    expect(-9.9996f, 3, 16, "-10.000");
    expect(0.0f, 3, 16, "0.000");
    expect(-0.0004f, 3, 16, "0.000");
    expect(-0.0006f, 3, 16, "-0.001");
    expect(12.0f, 0, 16, "12");
    expect(12.6f, 0, 16, "13");
    expect(1234567.0f, 0, 16, "1234567");
    expect(1.05f, 2, 16, "1.05");
    /* Cut to fit, never past the end. */
    expect(123.456f, 3, 8, "123.456");
    expect(123.456f, 3, 7, "123.45");
    expect(123.456f, 3, 5, "123");
    expect(123.456f, 3, 3, "12");

    /* Text -> float -> the same text, as the meter does with a reading. */
    for (int dec = 0; dec <= 4; dec++)
        for (int n = -99999; n <= 99999; n++) {
            char want[16];
            double v = n / pow(10, dec);
            snprintf(want, sizeof want, "%.*f", dec, v);
            expect((float)v, dec, 16, want);
        }

    printf("fmt_float: %u checks, %u failed\n", checks, fails);
    return fails != 0;
}
