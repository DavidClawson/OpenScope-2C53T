/*
 * fft_live.c — the live acquisition record as spectrum input. See fft_live.h.
 */
#include "fft_live.h"

uint16_t fft_live_prepare(const uint8_t *rec, uint16_t n,
                          int16_t *out, uint16_t out_cap)
{
    if (rec == 0 || out == 0 || n <= FFT_LIVE_HEAD_SKIP || out_cap == 0)
        return 0;

    uint16_t count = (uint16_t)(n - FFT_LIVE_HEAD_SKIP);
    if (count > out_cap)
        count = out_cap;

    /* Remove the record's OWN mean, not a nominal 128: at range 5 the input
     * sits around code 67 (bottom-clipped, EXP-53), and a 60-count residual
     * DC put a spike in bins 0..2 taller than the fundamental on the bench
     * (FFT-live S2, 2026-09-22). The peak search starts at bin 2 so the
     * header was right; the screen was not. */
    uint32_t sum = 0;
    for (uint16_t i = 0; i < count; i++)
        sum += rec[FFT_LIVE_HEAD_SKIP + i];
    int16_t mean = (int16_t)((sum + count / 2) / count);
    for (uint16_t i = 0; i < count; i++)
        out[i] = (int16_t)(((int16_t)rec[FFT_LIVE_HEAD_SKIP + i] - mean)
                           * FFT_LIVE_GAIN);
    return count;
}

void fft_live_add_frac(int16_t *out, const int8_t *frac, uint16_t count)
{
    if (out == 0 || frac == 0 || count == 0)
        return;
    int32_t sum = 0;
    for (uint16_t i = 0; i < count; i++) {
        out[i] = (int16_t)(out[i] + (int32_t)frac[FFT_LIVE_HEAD_SKIP + i] * FFT_LIVE_GAIN / 256);
        sum += out[i];
    }
    const int16_t dc = (int16_t)(sum / (int32_t)count);
    for (uint16_t i = 0; i < count; i++)
        out[i] = (int16_t)(out[i] - dc);
}

bool fft_live_axis_known(float sample_rate_hz)
{
    return sample_rate_hz > 0.0f;
}

float fft_live_bin_hz(float sample_rate_hz, uint16_t fft_size, uint16_t bin)
{
    if (!fft_live_axis_known(sample_rate_hz) || fft_size == 0)
        return 0.0f;
    return (float)bin * sample_rate_hz / (float)fft_size;
}

void fft_live_format_hz(float hz, char *buf, int bufsize)
{
    const char *unit;
    float val;

    if (bufsize <= 0)
        return;
    if (hz < 0.0f)
        hz = 0.0f;

    /* Round to the tenth that is printed, then pick the unit on the rounded
     * value so 999.96 Hz reads "1.0kHz" and not "1000.0Hz". Until 2026-09-22
     * the tenth was truncated: the 8 kHz fold at 0x10 (bin 1475 = 4497 Hz)
     * printed "4.4kHz" on the bench, and Nyquist at 0x0E (24,965 Hz) read
     * "24.9kHz". Truncation is a bias, always down, so it cannot be told
     * from a rate error by reading the screen. */
    long tenths;
    if (hz >= 999950.0f) {
        val = hz / 1000000.0f;
        unit = "MHz";
    } else if (hz >= 999.95f) {
        val = hz / 1000.0f;
        unit = "kHz";
    } else {
        val = hz;
        unit = "Hz";
    }
    tenths = (long)(val * 10.0f + 0.5f);

    int integer = (int)(tenths / 10);
    int frac = (int)(tenths % 10);

    int pos = 0;
    if (integer >= 100 && pos < bufsize - 1) buf[pos++] = (char)('0' + integer / 100);
    if (integer >= 10  && pos < bufsize - 1) buf[pos++] = (char)('0' + (integer / 10) % 10);
    if (pos < bufsize - 1) buf[pos++] = (char)('0' + integer % 10);
    if (pos < bufsize - 1) buf[pos++] = '.';
    if (pos < bufsize - 1) buf[pos++] = (char)('0' + frac);
    while (*unit && pos < bufsize - 1)
        buf[pos++] = *unit++;
    buf[pos] = '\0';
}

void fft_live_axis_label(float sample_rate_hz, uint16_t fft_size,
                         uint16_t bin, char *buf, int bufsize)
{
    if (bufsize <= 0)
        return;
    if (!fft_live_axis_known(sample_rate_hz) || fft_size == 0) {
        int pos = 0;
        if (pos < bufsize - 1) buf[pos++] = '-';
        if (pos < bufsize - 1) buf[pos++] = '-';
        buf[pos] = '\0';
        return;
    }
    fft_live_format_hz(fft_live_bin_hz(sample_rate_hz, fft_size, bin),
                       buf, bufsize);
}
