/*
 * A float as decimal text, rounded to the nearest last digit. The meter's
 * Min/Max, statistics and limits use it. It used to cut the extra digits off,
 * so a steady 5.008 V (stored as 5.00799989) showed "Min 5.007".
 */
#ifndef FMT_FLOAT_H
#define FMT_FLOAT_H

#include <stdint.h>

/* decimals: 0-6. The text is cut to fit buf_size, which must be at least 2. */
static inline void fmt_float(char *buf, int buf_size, float val, int decimals)
{
    uint32_t scale = 1;
    for (int d = 0; d < decimals; d++)
        scale *= 10;

    float mag = val < 0.0f ? -val : val;
    uint32_t whole = (uint32_t)mag;
    uint32_t frac = (uint32_t)((mag - (float)whole) * (float)scale + 0.5f);
    if (frac >= scale) {                /* 9.9996 to three places is 10.000 */
        whole++;
        frac = 0;
    }

    int i = 0;
    if (val < 0.0f && (whole || frac))  /* no "-0.000" */
        buf[i++] = '-';

    char digits[10];
    int n = 0;
    do {
        digits[n++] = (char)('0' + whole % 10);
        whole /= 10;
    } while (whole);
    while (n && i < buf_size - 1)
        buf[i++] = digits[--n];

    if (decimals > 0 && i < buf_size - 2) {
        buf[i++] = '.';
        for (int d = 0; d < decimals && i < buf_size - 1; d++) {
            scale /= 10;
            buf[i++] = (char)('0' + frac / scale % 10);
        }
    }
    buf[i] = '\0';
}

#endif
