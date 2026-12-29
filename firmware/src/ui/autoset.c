/*
 * OpenScope 2C53T: autoset decisions. See autoset.h.
 */
#include "autoset.h"

#include "../dsp/adc_rail.h"
#include "../dsp/trig_level.h"
#include "scope_cal.h"
#include "scope_timebase.h"

/* The smallest v with at least `need` samples <= v: a binary search over the
 * 256 codes, one counting pass per step, no histogram. */
static uint8_t level_at(const uint8_t *s, uint16_t n, uint32_t need)
{
    int lo = 0, hi = 255;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        uint32_t c = 0;
        for (uint16_t i = 0; i < n; i++)
            if (s[i] <= mid) c++;
        if (c >= need) hi = mid;
        else lo = mid + 1;
    }
    return (uint8_t)lo;
}

void autoset_stats(const uint8_t *s, uint16_t n, autoset_stats_t *out)
{
    out->lo = out->hi = 0;
    out->mean = 0.0f;
    out->clipped = false;
    if (s == 0 || n == 0u)
        return;
    const uint32_t tail = (n + 199u) / 200u;          /* 0.5 %, at least 1 */
    out->lo = level_at(s, n, tail);
    out->hi = level_at(s, n, (uint32_t)n - tail + 1u);
    uint32_t sum = 0, rail = 0;
    for (uint16_t i = 0; i < n; i++) {
        sum += s[i];
        if (adc_on_rail(s[i])) rail++;
    }
    out->mean = (float)sum / (float)n;
    out->clipped = (rail >= tail);
}

bool autoset_in_band(const autoset_stats_t *st)
{
    return !st->clipped && st->lo >= AUTOSET_ADC_LO && st->hi <= AUTOSET_ADC_HI;
}

float autoset_cycles_per_sample(const uint8_t *s, uint16_t n, uint8_t lo, uint8_t hi)
{
    if (s == 0 || hi < lo || (unsigned)(hi - lo) < AUTOSET_MIN_PP_COUNTS)
        return 0.0f;
    const int mid = ((int)lo + (int)hi) / 2;
    int h = ((int)hi - (int)lo) / 8;
    if (h < 2) h = 2;
    const int up = mid + h, dn = mid - h;
    bool armed = false;                 /* been below dn since the last rise */
    int first = -1, last = -1;
    uint32_t rises = 0;
    for (uint16_t i = 0; i < n; i++) {
        if (s[i] <= dn) {
            armed = true;
        } else if (armed && s[i] >= up) {
            armed = false;
            if (first < 0) first = i;
            last = i;
            rises++;
        }
    }
    if (rises < 2u || last <= first)
        return 0.0f;
    return (float)(rises - 1u) / (float)(last - first);
}

uint8_t autoset_pick_range(uint8_t ch, uint8_t from, float span_counts,
                           uint8_t floor, float target_div)
{
    const float g_from = scope_cal_mv_per_count(ch, from);
    float limit = target_div * SCOPE_CAL_COUNTS_PER_DIV;
    if (limit > (float)(AUTOSET_ADC_HI - AUTOSET_ADC_LO))
        limit = (float)(AUTOSET_ADC_HI - AUTOSET_ADC_LO);
    if (span_counts < 1.0f)
        span_counts = 1.0f;             /* one count of quantisation at least */
    if (g_from <= 0.0f)
        return AUTOSET_RANGES - 1u;
    for (uint8_t r = floor; r < AUTOSET_RANGES; r++) {
        const float g = scope_cal_mv_per_count(ch, r);
        if (g <= 0.0f)
            continue;
        if (span_counts * g_from / g <= limit)
            return r;
    }
    return AUTOSET_RANGES - 1u;
}

void autoset_vert_init(autoset_vert_t *v)
{
    v->floor = 0u;
    v->good = AUTOSET_NO_RANGE;
}

uint8_t autoset_vert_next(autoset_vert_t *v, uint8_t ch, uint8_t r,
                          const autoset_stats_t *st, float target_div)
{
    const uint8_t top = AUTOSET_RANGES - 1u;
    const float span = (float)st->hi - (float)st->lo;
    const bool inband = autoset_in_band(st);
    const bool fits = inband && span <= target_div * SCOPE_CAL_COUNTS_PER_DIV;

    if (fits) {
        if (v->good == AUTOSET_NO_RANGE || r < v->good)
            v->good = r;
    } else if (r + 1u > v->floor) {
        /* Nothing more sensitive than a range that did not fit can fit: a
         * signal only grows in counts as the range gets more sensitive. */
        v->floor = (uint8_t)(r + 1u);
    }
    if (v->good != AUTOSET_NO_RANGE && v->good < v->floor)
        v->good = AUTOSET_NO_RANGE;     /* a signal that changed under us */
    if (v->floor > top)
        return top;

    if (inband) {
        /* The span is a measurement here: scale it by the gain ratio. A pick
         * below r is a guess about where the level lands (its 0 V there is
         * unknown); the next capture checks it. */
        return autoset_pick_range(ch, r, span, v->floor, target_div);
    }
    /* Clipped or at the converter's edge: the span is not trustworthy. */
    if (v->good != AUTOSET_NO_RANGE)
        return (uint8_t)((v->floor + v->good) / 2u);   /* bisect towards a fit */
    uint8_t next = st->clipped ? (uint8_t)(r + 2u) : (uint8_t)(r + 1u);
    if (next < v->floor) next = v->floor;
    if (next > top) next = top;
    return next;
}

const uint8_t autoset_freq_codes[AUTOSET_FREQ_CODE_COUNT] = { 0x05, 0x08, 0x0B, 0x0E, 0x11, 0x14 };

/* |log(a/b)| without libm: compare the ratio either way round. */
static float ratio_dist(float a, float b)
{
    return (a > b) ? a / b : b / a;
}

uint8_t autoset_pick_timebase(float hz)
{
    if (!(hz > 0.0f))
        return 0xFFu;
    uint8_t best = 0xFFu;
    float best_d = 0.0f;
    for (uint8_t c = 0; c < SCOPE_TIMEBASE_CODE_COUNT; c++) {
        if (scope_timebase_get_tier(c) != SCOPE_TB_MEASURED)
            continue;
        const float fs = scope_timebase_sample_rate(c);
        if (fs <= 0.0f)
            continue;
        const float d = ratio_dist(hz * AUTOSET_SCREEN_SAMPLES / fs, AUTOSET_SCREEN_CYCLES);
        /* <= : on a tie the later code wins. Codes 0x00-0x04 all read
         * 125 MS/s (EXP-74); 0x04 is the one its in-band tones measured. */
        if (best == 0xFFu || d <= best_d) {
            best = c;
            best_d = d;
        }
    }
    return best;
}

bool autoset_has_swing(uint8_t ch, uint8_t range, uint8_t lo, uint8_t hi)
{
    if (hi < lo || (unsigned)(hi - lo) < AUTOSET_MIN_PP_COUNTS)
        return false;
    return (float)(hi - lo) * scope_cal_mv_per_count(ch, range) >= AUTOSET_SIGNAL_MV;
}

int32_t autoset_trigger_q4(float mid, int offset, bool fine)
{
    const float c = (mid + (float)offset) * 16.0f;
    int32_t q4 = (int32_t)(c < 0.0f ? c - 0.5f : c + 0.5f);
    if (!fine)
        q4 = (q4 + 8) & ~15;
    if (q4 < TRIG_LEVEL_Q4_MIN) q4 = TRIG_LEVEL_Q4_MIN;
    if (q4 > TRIG_LEVEL_Q4_MAX) q4 = TRIG_LEVEL_Q4_MAX;
    return q4;
}
