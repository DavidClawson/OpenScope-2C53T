/* Stand-ins for the hardware drivers: what the FPGA, the meter chip and the
 * battery would have told the UI. Each function answers as drivers/fpga.c
 * does in the release build (stock FPGA design: no peak detect, no averaging,
 * trigger on the screen only). Signals are made up; everything that measures,
 * scales, triggers on or draws them is the firmware's own code. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "at32f403a_407.h"
#include "fpga.h"
#include "meter_data.h"
#include "battery.h"
#include "flash_regions.h"
#include "scope_cal.h"
#include "scope_mask.h"
#include "scope_state.h"
#include "scope_timebase.h"
#include "settings_store.h"
#include "trig_edge.h"
#include "trig_level.h"
#include "ui.h"
#include "watchdog.h"
#include "sim.h"

sim_gpio_t      sim_gpio[5];
sim_dwt_t       sim_dwt;
sim_coredebug_t sim_coredebug;
uint32_t        system_core_clock = 240000000u;

/* ── signals on the inputs ──────────────────────────────────────────── */

typedef enum { W_NONE, W_SINE, W_SQUARE, W_TRIANGLE } wave_t;
typedef struct { wave_t w; double hz, vpp, dc; } src_t;
static const src_t presets[][2] = {
    { { W_SINE, 2000, 10, 0 },      { W_SQUARE, 1000, 3, 0 } },
    { { W_SINE, 50, 12, 0 },        { W_NONE, 0, 0, 0 } },
    { { W_SQUARE, 10000, 5, 2.5 },  { W_TRIANGLE, 10000, 2, 0 } },
    { { W_NONE, 0, 0, 0 },          { W_NONE, 0, 0, 0 } },
};
static int preset;

static double volts(const src_t *s, double t)
{
    double p = t * s->hz;
    p -= floor(p);
    switch (s->w) {
    case W_SINE:     return s->vpp / 2 * sin(2 * M_PI * p);
    case W_SQUARE:   return p < 0.5 ? s->vpp / 2 : -s->vpp / 2;
    case W_TRIANGLE: return s->vpp * (p < 0.5 ? 2 * p - 0.5 : 1.5 - 2 * p);
    default:         return 0;
    }
}

static const channel_state_t *chan(int ch)
{
    const scope_state_t *ss = scope_state_get();
    return ch ? &ss->ch2 : &ss->ch1;
}

/* ADC code of channel ch at time t, before noise. 0 V is raw 156, so the
 * record (raw - 28, record_code()) carries it at 128: where the boot offset
 * arms (DAC1 2048, TMR13 2544) and `fpga scope center` put a centred baseline
 * on the instrument, and where the fixed-scale view draws 0 V. Until
 * 2026-12-29 0 V was raw 128 (record 100), which only autofit could hide. */
static int vpos[2];                     /* vertical position (#146): 0 V at record 128 + vpos */

static double adc(int ch, double t)
{
    const src_t *s = &presets[preset][ch];
    const channel_state_t *c = chan(ch);
    double v = 0;
    if (c->coupling != COUPLING_GND)
        v = volts(s, t) + (c->coupling == COUPLING_DC ? s->dc : 0);
    const float k = scope_cal_volts_per_count((uint8_t)(ch + 1), c->vdiv_idx);
    return 128.0 + vpos[ch] - (double)FPGA_ADC_OFFSET + (k > 0 ? v / k : 0);
}

/* ── scope capture ──────────────────────────────────────────────────── */

fpga_state_t fpga;                      /* the UI reads it directly */
static uint8_t  rate_idx = 0x0C;
static int32_t  trig_q4 = 128 * 16;
static uint8_t  trig_src;
static uint32_t frame_gen, next_capture, last_trig;
static bool     data_ready, ordered, single_done, trig_any;
static double   sim_time;               /* where in the signal the last record ended */
static uint32_t noise = 1;

static int jitter(void)                 /* -1, 0 or 1: an ADC's own noise */
{
    noise = noise * 1103515245u + 12345u;
    const uint32_t r = (noise >> 16) & 15u;
    return r == 0 ? -1 : r == 1 ? 1 : 0;
}

static uint8_t record_code(double raw)
{
    int v = (int)lround(raw < 0 ? 0 : raw > 255 ? 255 : raw) + jitter();
    if (v > 255) v = 255;
    v += (int)FPGA_ADC_OFFSET;          /* the acquisition stores raw - 28 */
    return (uint8_t)(v < 0 ? 0 : v);
}

/* The next time after t where the source crosses the level on the chosen
 * edge, or a negative number if it does not within two periods. */
static double find_trigger(double t, double dt)
{
    const src_t *s = &presets[preset][trig_src];
    if (s->w == W_NONE) return -1;
    const double level = trig_q4 / 16.0;
    const bool rising = scope_state_get()->trigger.edge == TRIG_RISING;
    const double step = 1.0 / s->hz / 2048;
    double prev = adc(trig_src, t);
    for (int i = 1; i < 4200; i++) {
        const double v = adc(trig_src, t + i * step);
        if (rising ? (prev < level && v >= level) : (prev > level && v <= level)) {
            /* to the sub-step, or a slow timebase would show it as jitter */
            const double f = v == prev ? 0 : (level - prev) / (v - prev);
            return t + (i - 1 + f) * step;
        }
        prev = v;
    }
    (void)dt;
    return -1;
}

static void capture(void)
{
    const scope_state_t *ss = scope_state_get();
    const float fs = scope_timebase_sample_rate(rate_idx);
    const uint32_t tick = xTaskGetTickCount();
    const uint32_t fill_ms = (uint32_t)(1024.0f / fs * 1000.0f);

    scope_mask_service();
    if (!ss->running || scope_mask_hold_active()) return;
    if (ss->trigger.mode == TRIG_SINGLE && single_done) return;
    if ((int32_t)(tick - next_capture) < 0) return;
    next_capture = tick + fill_ms + 200;        /* the FPGA's ~200 ms hold (EXP-72) */

    const double dt = 1.0 / fs;
    sim_time += 0.2 + (tick % 97) * 1e-5;       /* not locked to the signal */
    const double hit = find_trigger(sim_time + 512 * dt, dt);
    if (hit < 0 && ss->trigger.mode != TRIG_AUTO) return;
    const double t0 = hit < 0 ? sim_time : hit - 512 * dt;

    frame_gen++;                                /* odd: committing */
    for (int i = 0; i < (int)FPGA_ADC_BUF_SIZE; i++) {
        fpga.ch1_buf[i] = record_code(adc(0, t0 + i * dt));
        fpga.ch2_buf[i] = record_code(adc(1, t0 + i * dt));
    }
    ordered = hit >= 0;
    frame_gen++;
    fpga.spi3_ok_count++;
    data_ready = true;
    if (hit >= 0) {
        trig_any = true;
        last_trig = tick;
        if (ss->trigger.mode == TRIG_SINGLE) single_done = true;
    }
    scope_mask_on_commit(fpga.ch1_buf, fpga.ch2_buf, hit >= 0, ordered, frame_gen);
}

void sim_hw_set_signal(int p)
{
    if (p >= 0 && p < (int)(sizeof presets / sizeof presets[0])) preset = p;
}

const volatile uint8_t *fpga_get_ch1_buf(void) { return fpga.ch1_buf; }
const volatile uint8_t *fpga_get_ch2_buf(void) { return fpga.ch2_buf; }
bool     fpga_data_ready(void)             { return data_ready; }
uint32_t fpga_acq_frame_generation(void)   { return frame_gen; }
bool     fpga_acq_record_time_ordered(void){ return ordered; }
uint8_t  fpga_acq_rate_idx_get(void)       { return rate_idx; }
uint8_t  fpga_acq_trig_source_get(void)    { return trig_src; }
int32_t  fpga_acq_trig_q4_get(void)        { return trig_q4; }

static bool reprime(void) { next_capture = xTaskGetTickCount() + 30; return true; }
bool fpga_apply_timebase(uint8_t code)     { rate_idx = code; return reprime(); }
static int32_t q4_clamp(int32_t q4)
{
    return q4 < TRIG_LEVEL_Q4_MIN ? TRIG_LEVEL_Q4_MIN : q4 > TRIG_LEVEL_Q4_MAX ? TRIG_LEVEL_Q4_MAX : q4;
}
/* As fpga.c: the level keeps its volts when its source's 0 V moves. */
bool fpga_apply_trigger_source(uint8_t s)
{
    if (s > 1u) return false;
    const int32_t d = (int32_t)(vpos[s] - vpos[trig_src]) * 16;
    trig_src = s;
    if (d) {
        scope_state_t *ss = scope_state_get();
        trig_q4 = q4_clamp(trig_q4 + d);
        trig_level_split_at(trig_q4, (TRIG_LEVEL_ZERO_CODE + vpos[trig_src]) * 16, &ss->trigger.level, &ss->trigger.fine);
    }
    return reprime();
}
int  fpga_vpos_get(uint8_t ch) { return vpos[ch ? 1 : 0]; }
bool fpga_apply_vpos(uint8_t ch, int p)
{
    if (ch > 1u) return false;
    p = scope_vpos_clamp(p);
    const int old = vpos[ch];
    vpos[ch] = p;
    if (ch == trig_src && p != old) {
        scope_state_t *ss = scope_state_get();
        trig_q4 = q4_clamp(trig_q4 + (int32_t)(p - old) * 16);
        trig_level_split_at(trig_q4, (TRIG_LEVEL_ZERO_CODE + p) * 16, &ss->trigger.level, &ss->trigger.fine);
    }
    return reprime();
}
bool fpga_apply_vdiv(uint8_t ch, uint8_t i){ (void)ch; (void)i; return reprime(); }
bool fpga_apply_coupling(uint8_t ch, uint8_t c) { (void)ch; (void)c; return reprime(); }
void fpga_apply_channel_routing(void)      { }
void remote_ops_service(QueueHandle_t dq)  { (void)dq; }   /* no USB, so nothing to serve */
bool fpga_apply_trigger_q4(int32_t q4)
{
    scope_state_t *ss = scope_state_get();
    if (q4 < TRIG_LEVEL_Q4_MIN) q4 = TRIG_LEVEL_Q4_MIN;
    if (q4 > TRIG_LEVEL_Q4_MAX) q4 = TRIG_LEVEL_Q4_MAX;
    trig_q4 = (q4 + 8) & ~15;           /* stock's design takes whole codes */
    trig_level_split_at(trig_q4, (TRIG_LEVEL_ZERO_CODE + vpos[trig_src]) * 16, &ss->trigger.level, &ss->trigger.fine);
    return reprime();
}
void fpga_acq_single_rearm(void) { single_done = false; reprime(); }

fpga_trig_state_t fpga_acq_trigger_state(void)
{
    const trigger_mode_t m = scope_state_get()->trigger.mode;
    if (m == TRIG_SINGLE) return single_done ? FPGA_TRIG_ST_DONE : FPGA_TRIG_ST_ARMED;
    const float fs = scope_timebase_sample_rate(rate_idx);
    uint32_t window = (uint32_t)(2.0f * (1024.0f / fs * 1000.0f + 250.0f)) + 500u;
    if (window < 1000u) window = 1000u;
    if (trig_any && xTaskGetTickCount() - last_trig <= window) return FPGA_TRIG_ST_TRIGD;
    return m == TRIG_NORMAL ? FPGA_TRIG_ST_WAIT : FPGA_TRIG_ST_AUTO;
}

bool fpga_acq_trig_index(const volatile uint8_t *rec, bool rising, int32_t *idx)
{
    *idx = trig_edge_anchor(rec, (int)trig_level_code(trig_q4) + (int)FPGA_ADC_OFFSET, rising);
    return *idx >= 0;
}
int fpga_acq_trig_anchor(const volatile uint8_t *rec, bool rising)
{
    int32_t i;
    return fpga_acq_trig_index(rec, rising, &i) ? (int)i : -1;
}

/* Our own FPGA design's extras: not in the release build. */
const volatile int8_t *fpga_acq_frac(const volatile uint8_t *p) { (void)p; return NULL; }
bool fpga_acq_peak_supported(void) { return false; }
bool fpga_acq_pos_supported(void)  { return false; }
bool fpga_acq_record_peak(void)    { return false; }
bool fpga_acq_fine_level(void)     { return false; }
bool fpga_acq_mode_set(fpga_acquire_t m)      { return m == FPGA_ACQ_PLAIN; }
bool fpga_acq_mode_possible(fpga_acquire_t m) { return m == FPGA_ACQ_PLAIN; }
fpga_acquire_t fpga_acq_mode_active(void)     { return FPGA_ACQ_PLAIN; }
fpga_acquire_t fpga_acq_mode_requested(void)  { return FPGA_ACQ_PLAIN; }

bool fpga_wrong_design(void)     { return false; }
bool fpga_service_requests(void) { return false; }
void fpga_scope_heartbeat(void)  {}
void fpga_set_meter_mux(bool on) { (void)on; }
void fpga_enter_scope_mode(void) { reprime(); }
void fpga_enter_siggen_mode(void){}
void fpga_scanner_run(void)      {}

/* ── meter ──────────────────────────────────────────────────────────── */

/* One reading per function, as the 12-byte frame the meter chip would send;
 * drivers/meter_data.c decodes it. Frames are from tests/test_meter_data.c:
 * raw captures where it has them, its built ones where it does not. */
static const char *const meter_frames[METER_SUBMODE_COUNT] = {
    "5AA5C6F7EBEB0F000200014E",     /* DC V         5.008 V  */
    "5AA5A5ADEDBF0D0002000031",     /* AC V         228.2 V  */
    NULL, NULL, NULL, NULL,         /* currents: built below */
    "5AA5C49F8ACA472080000000",     /* Resistance   9.775 k  */
    "5AA500E01B8A0A2800000132",     /* Continuity   0.17 Ohm */
    NULL,                           /* Diode                 */
    "5AA504EAEBFB2710000000DB",     /* Capacitance  100.6 nF */
    NULL,                           /* Temperature           */
};

static void frame_digits(uint8_t f[12], int a, int b, int c, int d, uint16_t extra)
{
    static const uint8_t seg[10] = { 0xEB,0x0A,0xAD,0x8F,0x4E,0xC7,0xE7,0x8A,0xEF,0xCF };
    const uint8_t n0 = seg[a], n1 = seg[b], n2 = seg[c], n3 = seg[d];
    memset(f, 0, 12);
    f[0] = 0x5A; f[1] = 0xA5;
    f[2] = n0 & 0xF0;
    f[3] = (uint8_t)((n1 & 0xF0) | (n0 & 0x0F));
    f[4] = (uint8_t)((n2 & 0xF0) | (n1 & 0x0F));
    f[5] = (uint8_t)((n3 & 0xF0) | (n2 & 0x0F));
    f[6] = n3 & 0x0F;
    f[10] = (uint8_t)(extra >> 8); f[11] = (uint8_t)extra;
}

static void meter_frame(void)
{
    uint8_t f[12];
    const uint8_t m = meter_submode;
    if (m >= METER_SUBMODE_COUNT) return;
    if (meter_frames[m]) {
        for (int i = 0; i < 12; i++) {
            const char h[3] = { meter_frames[m][2 * i], meter_frames[m][2 * i + 1], 0 };
            f[i] = (uint8_t)strtoul(h, NULL, 16);
        }
    } else switch (m) {
        case 8:  frame_digits(f, 0, 6, 1, 2, 0); break;
        case 10: frame_digits(f, 0, 2, 3, 4, 0); break;
        default: frame_digits(f, 1, 2, 3, 4, (m == 4 || m == 5) ? 0x0031 : 0); break;
    }
    meter_data_process_frame(f, m);
}

static uint32_t next_meter;
void fpga_set_meter_mode(uint8_t submode)
{
    meter_data_invalidate(submode);
    next_meter = xTaskGetTickCount() + 400;     /* the chip settling */
}
void fpga_request_meter_mode(uint8_t submode) { fpga_set_meter_mode(submode); }

/* ── everything else the UI asks for ────────────────────────────────── */

uint8_t  battery_percent(void)     { return 80; }
uint8_t  battery_is_charging(void) { return 0; }
uint8_t  battery_is_critical(void) { return 0; }
void     battery_update(void)      {}

static task_health_t health[2];
static int nhealth;
int  health_register(const char *name, TaskHandle_t h)
{
    if (nhealth == 2) return -1;
    health[nhealth] = (task_health_t){ .name = name, .handle = h, .stack_hwm = 200, .registered = true };
    return nhealth++;
}
void health_checkin(int slot)      { (void)slot; }
void health_check(void)            {}
int  health_get_count(void)        { return nhealth; }
bool health_is_stalled(int slot)   { (void)slot; return false; }
const task_health_t *health_get_tasks(void) { return health; }

/* Nothing is saved: every start is a factory-fresh unit. */
void settings_store_note_change(uint32_t t) { (void)t; }
bool settings_store_service(uint32_t t)     { (void)t; return false; }
bool settings_store_flush(uint32_t t)       { (void)t; return false; }

static uint16_t dac_buf[4096];
uint16_t *dac_output_get_buffer(void)    { return dac_buf; }
void     dac_output_pause(void)          {}
void     dac_output_start(uint16_t n, uint16_t div, uint16_t pr) { (void)n; (void)div; (void)pr; }
void     dac_output_stop(void)           {}
void     scope_trigger_dac_init(void)           {}
void     scope_trigger_dac_raw(uint16_t c)      { (void)c; }
uint16_t scope_trigger_dac_last(void)           { return 2048; }
void     scope_trigger_ch2_init(void)           {}
void     scope_trigger_ch2_raw(uint16_t c)      { (void)c; }
uint16_t scope_trigger_ch2_last(void)           { return 2048; }
bool     usb_debug_connected(void)              { return true; }   /* no auto power-off */

void sim_hw_init(void)
{
    GPIOC->idt |= 1u << 8;              /* POWER (PC8) is active low */
    fpga.initialized = true;
    rate_idx = scope_state_get()->timebase_idx;
    fpga_apply_trigger_q4(trig_level_q4_at(scope_state_get()->trigger.level, 0, (TRIG_LEVEL_ZERO_CODE + vpos[trig_src]) * 16));
}

void sim_hw_tick(void)
{
    const uint32_t t = xTaskGetTickCount();
    if (current_mode == MODE_OSCILLOSCOPE) capture();
    if (current_mode == MODE_MULTIMETER && (int32_t)(t - next_meter) >= 0) {
        next_meter = t + 250;
        meter_frame();
    }
}
