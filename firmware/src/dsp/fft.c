/*
 * FFT Engine - Phase 2: 4096-point with averaging and max hold
 *
 * A correct, windowed FFT with dB output, peak detection,
 * exponential moving average, and max hold envelope.
 * Uses only float math (hardware FPU on Cortex-M4F).
 * When USE_CMSIS_DSP is defined, uses ARM's arm_rfft_fast_f32().
 * Otherwise falls back to custom radix-2 DIT. No other dependencies.
 *
 * Memory: ~96KB radix-2 / ~80KB CMSIS, from the shared pool (no heap, no .bss).
 */

#include "fft.h"
#include "shared_mem.h"
#include <math.h>
#include <string.h>

#ifdef USE_CMSIS_DSP
#include "arm_math.h"
static arm_rfft_fast_instance_f32 fft_instance;
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846f
#endif

/* Minimum magnitude to avoid log10(0) */
#define FFT_FLOOR 1e-10f

/* Peak detection: must be this many dB above noise floor */
#define FFT_PEAK_THRESHOLD_DB (-60.0f)

/* ═══════════════════════════════════════════════════════════════════
 * Pool buffers (80KB CMSIS / 96KB radix-2 — see SHMEM_NEED_FFT)
 * ═══════════════════════════════════════════════════════════════════ */

/*
 * FFT buffers use the shared memory pool (150KB available).
 * Pointers are set by fft_init() via shared_mem_acquire().
 *
 * Layout in pool:
 *   [0]     fft_buf/fft_input  32KB (radix2) or 16KB+16KB (CMSIS)
 *   [32KB]  window_coeffs      16KB
 *   [48KB]  magnitude_buf       8KB
 *   [56KB]  avg_buf             8KB
 *   [64KB]  max_hold_buf        8KB
 *   [72KB]  twiddle_re          8KB (radix2 only)
 *   [80KB]  twiddle_im          8KB (radix2 only)
 *   then    sample_buf          8KB (int16_t[FFT_SIZE], BOTH paths)
 *   Total: 80KB (CMSIS) or 96KB (radix2) of 150KB pool
 *
 * The sample_buf line is the one this comment used to omit, which is where the
 * old "72KB / 88KB" figures — and the wrong SHMEM_NEED_FFT — came from.
 */
static float *fft_buf = 0;
static float *window_coeffs = 0;
static float *magnitude_buf = 0;
static float *avg_buf = 0;
static float *max_hold_buf = 0;
static int16_t *sample_buf = 0;    /* ADC sample scratch buffer (in pool) */

#ifndef USE_CMSIS_DSP
static float *twiddle_re = 0;
static float *twiddle_im = 0;
#endif

#ifdef USE_CMSIS_DSP
/* CMSIS path aliases — fft_buf is split into input + output halves */
static float *fft_input = 0;
static float *fft_cmsis_output = 0;
#endif

static void fft_setup_pointers(uint8_t *pool)
{
    fft_buf       = (float *)(pool);
    window_coeffs = (float *)(pool + FFT_SIZE * 2 * sizeof(float));
    magnitude_buf = (float *)(pool + FFT_SIZE * 2 * sizeof(float) + FFT_SIZE * sizeof(float));
    avg_buf       = magnitude_buf + FFT_BINS;
    max_hold_buf  = avg_buf + FFT_BINS;
#ifdef USE_CMSIS_DSP
    fft_input        = fft_buf;
    fft_cmsis_output = fft_buf + FFT_SIZE;
    /* Sample buffer after max_hold (72KB offset) */
    sample_buf    = (int16_t *)(max_hold_buf + FFT_BINS);
#else
    twiddle_re    = max_hold_buf + FFT_BINS;
    twiddle_im    = twiddle_re + FFT_SIZE / 2;
    /* Sample buffer after twiddle tables (88KB offset) */
    sample_buf    = (int16_t *)(twiddle_im + FFT_SIZE / 2);
#endif
}

/* The waterfall history buffer is a sub-tenant of this region (see
 * SHMEM_FFT_WATERFALL_OFFSET). Pin the relationship at compile time so raising
 * FFT_SIZE, or switching to the larger radix-2 layout, breaks the build rather
 * than silently overwriting the waterfall — or being overwritten by it. */
#ifdef USE_CMSIS_DSP
#define FFT_POOL_LAYOUT_END  (FFT_SIZE * 14 + FFT_BINS * 12)
#else
#define FFT_POOL_LAYOUT_END  (FFT_SIZE * 18 + FFT_BINS * 12)
#endif
_Static_assert(FFT_POOL_LAYOUT_END <= SHMEM_FFT_WATERFALL_OFFSET,
               "FFT pool layout has grown into the waterfall sub-tenant region");

/* Second, independent tie: the DIAGNOSTIC figure must equal the REAL layout.
 * SHMEM_NEED_FFT was a hand-maintained 90112 that matched neither layout (it
 * was radix-2 minus sample_buf) and fed the About/health screens. It is now
 * derived from FFT_SIZE/FFT_BINS in shared_mem.h; this pins the derivation to
 * the pointer arithmetic above so the two cannot drift apart again.
 *
 * This does NOT make the assert above redundant, and that one must stay: the
 * two check different things. This one says "the reported size is the real
 * size"; that one says "the real size fits below the waterfall". Raising
 * FFT_SIZE to 8192 keeps THIS assert satisfied (both sides scale) while the
 * one above fires — which is the collision it was added to catch. */
_Static_assert(FFT_POOL_LAYOUT_END == SHMEM_NEED_FFT,
               "SHMEM_NEED_FFT no longer matches the real FFT pool layout");

/* Current configuration */
static fft_config_t current_cfg;
static bool initialized = false;
static bool avg_primed = false;              /* Has avg_buf been initialized? */

/* ═══════════════════════════════════════════════════════════════════
 * Window coefficient computation
 * ═══════════════════════════════════════════════════════════════════ */

static void compute_window(fft_window_t type)
{
    uint16_t i;
    float n = (float)FFT_SIZE;

    for (i = 0; i < FFT_SIZE; i++) {
        float x = (float)i / (n - 1.0f);
        switch (type) {
        case FFT_WINDOW_HANNING:
            window_coeffs[i] = 0.5f * (1.0f - cosf(2.0f * M_PI * x));
            break;
        case FFT_WINDOW_HAMMING:
            window_coeffs[i] = 0.54f - 0.46f * cosf(2.0f * M_PI * x);
            break;
        case FFT_WINDOW_BLACKMAN_HARRIS:
            window_coeffs[i] = 0.35875f
                - 0.48829f * cosf(2.0f * M_PI * x)
                + 0.14128f * cosf(4.0f * M_PI * x)
                - 0.01168f * cosf(6.0f * M_PI * x);
            break;
        case FFT_WINDOW_FLAT_TOP:
            window_coeffs[i] = 0.21557895f
                - 0.41663158f * cosf(2.0f * M_PI * x)
                + 0.277263158f * cosf(4.0f * M_PI * x)
                - 0.083578947f * cosf(6.0f * M_PI * x)
                + 0.006947368f * cosf(8.0f * M_PI * x);
            break;
        case FFT_WINDOW_RECTANGULAR:
        default:
            window_coeffs[i] = 1.0f;
            break;
        }
    }
}

#ifndef USE_CMSIS_DSP
/* ═══════════════════════════════════════════════════════════════════
 * Twiddle factor precomputation (radix-2 fallback only)
 * ═══════════════════════════════════════════════════════════════════ */

static void compute_twiddles(void)
{
    uint16_t i;
    for (i = 0; i < FFT_SIZE / 2; i++) {
        float angle = -2.0f * M_PI * (float)i / (float)FFT_SIZE;
        twiddle_re[i] = cosf(angle);
        twiddle_im[i] = sinf(angle);
    }
}

/* ═══════════════════════════════════════════════════════════════════
 * Bit-reversal permutation
 * ═══════════════════════════════════════════════════════════════════ */

static uint16_t bit_reverse(uint16_t x, uint16_t log2n)
{
    uint16_t result = 0;
    uint16_t i;
    for (i = 0; i < log2n; i++) {
        result = (uint16_t)((result << 1) | (x & 1));
        x >>= 1;
    }
    return result;
}

/* ═══════════════════════════════════════════════════════════════════
 * Radix-2 Decimation-in-Time FFT (in-place)
 *
 * Input/output: fft_buf[] as interleaved [re0, im0, re1, im1, ...]
 * ═══════════════════════════════════════════════════════════════════ */

static void radix2_fft(void)
{
    uint16_t n = FFT_SIZE;
    uint16_t log2n = 0;
    uint16_t temp = n;

    while (temp > 1) {
        log2n++;
        temp >>= 1;
    }

    /* Bit-reversal permutation */
    uint16_t i;
    for (i = 0; i < n; i++) {
        uint16_t j = bit_reverse(i, log2n);
        if (j > i) {
            float tmp_re = fft_buf[i * 2];
            float tmp_im = fft_buf[i * 2 + 1];
            fft_buf[i * 2]     = fft_buf[j * 2];
            fft_buf[i * 2 + 1] = fft_buf[j * 2 + 1];
            fft_buf[j * 2]     = tmp_re;
            fft_buf[j * 2 + 1] = tmp_im;
        }
    }

    /* Butterfly stages */
    uint16_t stage;
    for (stage = 1; stage <= log2n; stage++) {
        uint16_t half_size = (uint16_t)(1 << (stage - 1));
        uint16_t full_size = (uint16_t)(1 << stage);
        uint16_t twiddle_step = n >> stage;

        uint16_t group;
        for (group = 0; group < n; group += full_size) {
            uint16_t k;
            for (k = 0; k < half_size; k++) {
                uint16_t idx_top = group + k;
                uint16_t idx_bot = group + k + half_size;
                uint16_t tw_idx = k * twiddle_step;

                float tw_re = twiddle_re[tw_idx];
                float tw_im = twiddle_im[tw_idx];

                float bot_re = fft_buf[idx_bot * 2];
                float bot_im = fft_buf[idx_bot * 2 + 1];

                float prod_re = bot_re * tw_re - bot_im * tw_im;
                float prod_im = bot_re * tw_im + bot_im * tw_re;

                fft_buf[idx_bot * 2]     = fft_buf[idx_top * 2]     - prod_re;
                fft_buf[idx_bot * 2 + 1] = fft_buf[idx_top * 2 + 1] - prod_im;
                fft_buf[idx_top * 2]     += prod_re;
                fft_buf[idx_top * 2 + 1] += prod_im;
            }
        }
    }
}
#endif /* !USE_CMSIS_DSP */

/* ═══════════════════════════════════════════════════════════════════
 * Peak detection
 * ═══════════════════════════════════════════════════════════════════ */

static void find_peaks(const float *mag_db, uint16_t num_bins,
                       float bin_width_hz, fft_peak_t *peaks,
                       uint8_t max_peaks, uint8_t *num_found)
{
    *num_found = 0;

    float global_max = -200.0f;
    uint16_t i;
    for (i = 1; i < num_bins; i++) {
        if (mag_db[i] > global_max)
            global_max = mag_db[i];
    }

    float threshold = global_max + FFT_PEAK_THRESHOLD_DB;

    for (i = 2; i < num_bins - 1; i++) {
        if (mag_db[i] > mag_db[i - 1] &&
            mag_db[i] > mag_db[i + 1] &&
            mag_db[i] > threshold) {

            if (*num_found < max_peaks) {
                uint8_t pos = *num_found;
                while (pos > 0 && mag_db[i] > peaks[pos - 1].level_db) {
                    peaks[pos] = peaks[pos - 1];
                    pos--;
                }
                peaks[pos].bin = i;
                peaks[pos].freq_hz = (float)i * bin_width_hz;
                peaks[pos].level_db = mag_db[i];
                peaks[pos].label[0] = '\0';
                (*num_found)++;
            } else if (mag_db[i] > peaks[max_peaks - 1].level_db) {
                uint8_t pos = max_peaks - 1;
                while (pos > 0 && mag_db[i] > peaks[pos - 1].level_db) {
                    peaks[pos] = peaks[pos - 1];
                    pos--;
                }
                peaks[pos].bin = i;
                peaks[pos].freq_hz = (float)i * bin_width_hz;
                peaks[pos].level_db = mag_db[i];
                peaks[pos].label[0] = '\0';
            }
        }
    }
}

/* ═══════════════════════════════════════════════════════════════════
 * Harmonic labeling
 * ═══════════════════════════════════════════════════════════════════ */

static void label_harmonics(fft_peak_t *peaks, uint8_t num_peaks)
{
    if (num_peaks == 0) return;

    /* Find the strongest peak */
    uint8_t strongest_idx = 0;
    float strongest_mag = peaks[0].level_db;
    uint8_t i;
    for (i = 1; i < num_peaks; i++) {
        if (peaks[i].level_db > strongest_mag) {
            strongest_mag = peaks[i].level_db;
            strongest_idx = i;
        }
    }

    /* Find fundamental: lowest-BIN peak within 20dB of strongest. Bins, not
     * freq_hz: harmonic tags are ratios between bins and stay true when the
     * sample rate is unknown (freq_hz all 0 — see fft_set_sample_rate). */
    uint8_t fund_idx = strongest_idx;
    uint16_t fund_bin_i = peaks[strongest_idx].bin;
    float mag_threshold = strongest_mag - 20.0f;

    for (i = 0; i < num_peaks; i++) {
        if (peaks[i].level_db >= mag_threshold &&
            peaks[i].bin < fund_bin_i) {
            fund_bin_i = peaks[i].bin;
            fund_idx = i;
        }
    }

    /* Label the fundamental */
    peaks[fund_idx].label[0] = 'F';
    peaks[fund_idx].label[1] = 'u';
    peaks[fund_idx].label[2] = 'n';
    peaks[fund_idx].label[3] = 'd';
    peaks[fund_idx].label[4] = '\0';

    if (fund_bin_i == 0) return;
    float fund_bin = (float)fund_bin_i;

    /* Check each other peak for harmonic relationship */
    for (i = 0; i < num_peaks; i++) {
        if (i == fund_idx) continue;

        float ratio = (float)peaks[i].bin / fund_bin;
        int n = (int)(ratio + 0.5f);

        if (n >= 2 && n <= 9) {
            float expected_bin = fund_bin * (float)n;
            float diff = (float)peaks[i].bin - expected_bin;
            if (diff < 0.0f) diff = -diff;

            if (diff <= 1.5f) {
                peaks[i].label[0] = 'H';
                peaks[i].label[1] = (char)('0' + n);
                peaks[i].label[2] = '\0';
            }
        }
    }
}

/* ═══════════════════════════════════════════════════════════════════
 * Public API
 * ═══════════════════════════════════════════════════════════════════ */

void fft_init(const fft_config_t *cfg)
{
    /* Acquire shared memory pool for FFT buffers */
    uint8_t *pool = shared_mem_acquire(SHMEM_OWNER_FFT);
    fft_setup_pointers(pool);

    current_cfg = *cfg;

    /* Set defaults for zoom if not specified */
    if (current_cfg.zoom_start_bin == 0)
        current_cfg.zoom_start_bin = 1;
    if (current_cfg.zoom_end_bin == 0)
        current_cfg.zoom_end_bin = FFT_BINS - 1;

    compute_window(cfg->window);
#ifdef USE_CMSIS_DSP
    arm_rfft_fast_init_f32(&fft_instance, FFT_SIZE);
#else
    compute_twiddles();
#endif

    /* Initialize averaging and max hold buffers */
    uint16_t i;
    for (i = 0; i < FFT_BINS; i++) {
        avg_buf[i] = -200.0f;
        max_hold_buf[i] = -200.0f;
    }
    avg_primed = false;
    initialized = true;
}

void fft_deinit(void)
{
    if (!initialized)
        return;
    initialized = false;
    shared_mem_release();
    /* The views test this one before they start. The working pointers stay:
     * the input task can get here while the display task is inside
     * fft_process(), which would then write its result from address 0 on. The
     * pool is static, so a late write there can at worst spoil one frame. */
    sample_buf = 0;
}

int16_t *fft_get_sample_buf(void)
{
    return sample_buf;
}

bool fft_is_initialized(void)
{
    return initialized;
}

void fft_process(const int16_t *samples, uint16_t num_samples,
                 fft_result_t *result)
{
    if (!initialized)
        return;

    uint16_t i;
    uint16_t count = (num_samples < FFT_SIZE) ? num_samples : FFT_SIZE;

    result->num_bins = FFT_BINS;
    result->bin_width_hz = (current_cfg.sample_rate_hz > 0.0f)
                           ? current_cfg.sample_rate_hz / (float)FFT_SIZE
                           : 0.0f;

    /* A record shorter than FFT_SIZE is zero-padded (which interpolates the
     * spectrum and is fine) — but the window must span the RECORD, not the
     * transform. Indexing the precomputed FFT_SIZE-point window with stride
     * FFT_SIZE/count stretches it over the `count` real samples, so a
     * 896-sample live record gets a full symmetric Hann rather than the
     * first 22 % of one (a ramp from 0 to 0.4 and then a cliff at the
     * zero-padding, which costs the sidelobe rejection the window exists
     * for). For count == FFT_SIZE this is the identity. */
#define FFT_WINDOW_AT(idx) \
    window_coeffs[(count == FFT_SIZE) ? (idx) \
                  : (uint16_t)((uint32_t)(idx) * FFT_SIZE / count)]

#ifdef USE_CMSIS_DSP
    /* ── CMSIS-DSP path ── */

    /* Step 1: Window the real-valued input */
    for (i = 0; i < count; i++)
        fft_input[i] = (float)samples[i] * FFT_WINDOW_AT(i);
    for (i = count; i < FFT_SIZE; i++)
        fft_input[i] = 0.0f;

    /* Step 2: Real FFT */
    arm_rfft_fast_f32(&fft_instance, fft_input, fft_cmsis_output, 0);

    /* Step 3: Magnitude in dB.
     * arm_rfft_fast_f32 packs DC and Nyquist in first two elements:
     *   output[0] = DC real, output[1] = Nyquist real */
    float scale = 2.0f / (float)FFT_SIZE;

    arm_cmplx_mag_f32(&fft_cmsis_output[2], &magnitude_buf[1], FFT_BINS - 1);
    arm_scale_f32(&magnitude_buf[1], scale, &magnitude_buf[1], FFT_BINS - 1);

    /* DC bin (no 2x factor) */
    {
        float dc_mag = fabsf(fft_cmsis_output[0]) / (float)FFT_SIZE;
        if (dc_mag < FFT_FLOOR) dc_mag = FFT_FLOOR;
        magnitude_buf[0] = 20.0f * log10f(dc_mag);
    }

    /* Convert bins 1..N/2-1 to dB */
    for (i = 1; i < FFT_BINS; i++) {
        if (magnitude_buf[i] < FFT_FLOOR)
            magnitude_buf[i] = FFT_FLOOR;
        magnitude_buf[i] = 20.0f * log10f(magnitude_buf[i]);
    }

#else
    /* ── Custom radix-2 fallback ── */

    /* Step 1: Convert int16 to float, apply window, load into complex buffer */
    for (i = 0; i < count; i++) {
        fft_buf[i * 2]     = (float)samples[i] * FFT_WINDOW_AT(i);
        fft_buf[i * 2 + 1] = 0.0f;
    }

    /* Zero-pad if input shorter than FFT size */
    for (i = count; i < FFT_SIZE; i++) {
        fft_buf[i * 2]     = 0.0f;
        fft_buf[i * 2 + 1] = 0.0f;
    }

    /* Step 2: Run FFT */
    radix2_fft();

    /* Step 3: Compute magnitude in dB for positive frequencies */
    float scale = 2.0f / (float)FFT_SIZE;

    for (i = 0; i < FFT_BINS; i++) {
        float re = fft_buf[i * 2];
        float im = fft_buf[i * 2 + 1];
        float mag = sqrtf(re * re + im * im) * scale;

        if (mag < FFT_FLOOR)
            mag = FFT_FLOOR;

        magnitude_buf[i] = 20.0f * log10f(mag);
    }

    /* DC bin doesn't get the 2x factor */
    {
        float re = fft_buf[0];
        float im = fft_buf[1];
        float mag = sqrtf(re * re + im * im) / (float)FFT_SIZE;
        if (mag < FFT_FLOOR) mag = FFT_FLOOR;
        magnitude_buf[0] = 20.0f * log10f(mag);
    }
#endif /* USE_CMSIS_DSP */

    result->level_db = magnitude_buf;

    /* Step 4: Exponential moving average */
    if (current_cfg.avg_count > 0) {
        float alpha = 1.0f / (float)current_cfg.avg_count;
        if (!avg_primed) {
            /* First frame: copy directly */
            for (i = 0; i < FFT_BINS; i++)
                avg_buf[i] = magnitude_buf[i];
            avg_primed = true;
        } else {
            for (i = 0; i < FFT_BINS; i++)
                avg_buf[i] = avg_buf[i] * (1.0f - alpha) + magnitude_buf[i] * alpha;
        }
        result->avg_db = avg_buf;
    } else {
        result->avg_db = NULL;
    }

    /* Step 5: Max hold */
    if (current_cfg.max_hold) {
        for (i = 0; i < FFT_BINS; i++) {
            if (magnitude_buf[i] > max_hold_buf[i])
                max_hold_buf[i] = magnitude_buf[i];
        }
        result->max_hold_db = max_hold_buf;
    } else {
        result->max_hold_db = NULL;
    }

    /* Step 6: Find peaks (use averaged data if available) */
    const float *peak_source = (result->avg_db != NULL) ? result->avg_db : magnitude_buf;

    result->num_peaks = 0;
    result->peak_freq_hz = 0.0f;
    result->peak_mag_db = -200.0f;

    if (current_cfg.peak_count > 0) {
        find_peaks(peak_source, FFT_BINS,
                   result->bin_width_hz, result->peaks,
                   current_cfg.peak_count, &result->num_peaks);

        if (result->num_peaks > 0) {
            result->peak_freq_hz = result->peaks[0].freq_hz;
            result->peak_mag_db  = result->peaks[0].level_db;
        }

        /* Label harmonics relative to fundamental */
        label_harmonics(result->peaks, result->num_peaks);
    }
}

const fft_config_t *fft_get_config(void)
{
    return &current_cfg;
}

void fft_set_sample_rate(float sample_rate_hz)
{
    current_cfg.sample_rate_hz = (sample_rate_hz > 0.0f) ? sample_rate_hz : 0.0f;
}

void fft_set_window(fft_window_t window)
{
    current_cfg.window = window;
    compute_window(window);
}

fft_window_t fft_cycle_window(void)
{
    fft_window_t next = (fft_window_t)((current_cfg.window + 1) % FFT_WINDOW_COUNT);
    fft_set_window(next);
    return next;
}

void fft_set_averaging(uint8_t count)
{
    current_cfg.avg_count = count;
    avg_primed = false;
}

void fft_set_max_hold(bool enable)
{
    current_cfg.max_hold = enable;
    if (enable)
        fft_reset_max_hold();
}

void fft_reset_max_hold(void)
{
    uint16_t i;
    for (i = 0; i < FFT_BINS; i++)
        max_hold_buf[i] = -200.0f;
}

float fft_adjust_ref_level(float delta_db)
{
    current_cfg.ref_level_db += delta_db;
    return current_cfg.ref_level_db;
}

void fft_zoom_in(void)
{
    uint16_t center = (current_cfg.zoom_start_bin + current_cfg.zoom_end_bin) / 2;
    uint16_t span = current_cfg.zoom_end_bin - current_cfg.zoom_start_bin;
    uint16_t new_span = span / 2;

    if (new_span < 16) new_span = 16;  /* Minimum 16 bins visible */

    uint16_t half = new_span / 2;
    current_cfg.zoom_start_bin = (center > half) ? center - half : 1;
    current_cfg.zoom_end_bin = current_cfg.zoom_start_bin + new_span;
    if (current_cfg.zoom_end_bin >= FFT_BINS)
        current_cfg.zoom_end_bin = FFT_BINS - 1;
}

void fft_zoom_out(void)
{
    uint16_t center = (current_cfg.zoom_start_bin + current_cfg.zoom_end_bin) / 2;
    uint16_t span = current_cfg.zoom_end_bin - current_cfg.zoom_start_bin;
    uint16_t new_span = span * 2;

    if (new_span >= FFT_BINS - 1) {
        current_cfg.zoom_start_bin = 1;
        current_cfg.zoom_end_bin = FFT_BINS - 1;
        return;
    }

    uint16_t half = new_span / 2;
    current_cfg.zoom_start_bin = (center > half) ? center - half : 1;
    current_cfg.zoom_end_bin = current_cfg.zoom_start_bin + new_span;
    if (current_cfg.zoom_end_bin >= FFT_BINS)
        current_cfg.zoom_end_bin = FFT_BINS - 1;
}

void fft_auto_configure(const int16_t *samples, uint16_t num_samples)
{
    int crossings = 0;
    int i;
    for (i = 1; i < (int)num_samples; i++) {
        if ((samples[i - 1] >= 0 && samples[i] < 0) ||
            (samples[i - 1] < 0 && samples[i] >= 0))
            crossings++;
    }
    float est_freq = (float)crossings * current_cfg.sample_rate_hz
                     / (2.0f * (float)num_samples);

    if (est_freq > 0.0f) {
        float max_freq = est_freq * 12.0f;
        uint16_t max_bin = (uint16_t)(max_freq / (current_cfg.sample_rate_hz / (float)FFT_SIZE));
        if (max_bin > FFT_BINS - 1) max_bin = FFT_BINS - 1;
        if (max_bin < 32) max_bin = 32;
        current_cfg.zoom_start_bin = 1;
        current_cfg.zoom_end_bin = max_bin;
    }
}
