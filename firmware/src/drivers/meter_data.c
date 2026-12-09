/*
 * OpenScope 2C53T - Meter Data Parser
 *
 * Implements BCD digit extraction from FPGA USART2 RX frames and mirrors the
 * stock DMM display-state machine documented under reverse_engineering/.
 *
 * USART2 RX data frame format (12 bytes):
 *   [0] = 0x5A  (header byte 1)
 *   [1] = 0xA5  (header byte 2)
 *   [2]-[6] = packed BCD nibble pairs (measurement digits)
 *   [7] = status flags (AC, auto-range, overload, polarity)
 *   [8]-[9] = additional status
 *   [10]-[11] = extra data (auxiliary meter status/frequency candidates)
 *
 * BCD extraction: digits are encoded as cross-byte nibble pairs:
 *   digit0 = lookup((rx[2] & 0xF0) | (rx[3] & 0x0F))
 *   digit1 = lookup((rx[3] & 0xF0) | (rx[4] & 0x0F))
 *   digit2 = lookup((rx[4] & 0xF0) | (rx[5] & 0x0F))
 *   digit3 = lookup((rx[5] & 0xF0) | (rx[6] & 0x0F))
 */

#include "meter_data.h"
#include "fpga_meter_plan.h"
#include <string.h>

/* ═══════════════════════════════════════════════════════════════════
 * Global State
 * ═══════════════════════════════════════════════════════════════════ */

meter_reading_t meter_reading;

/* Distinct frame[6] history — see meter_data.h for semantics. */
uint8_t meter_f6_history[METER_F6_HISTORY_LEN];
uint8_t meter_f6_history_count;

meter_frame_history_t meter_frame_history[METER_FRAME_HISTORY_LEN];
uint8_t meter_frame_history_count;
uint8_t meter_frame_history_head;

static volatile uint32_t meter_reading_seq;
static volatile uint8_t meter_writer_lock;

/* The SoC echoed the function word we commanded (fpga.c sets it before each
 * frame). Then a frame in an AC function IS an AC reading: the 45-65 Hz
 * "line frequency" evidence below dates from when the SoC sat in its power-on
 * auto mode and an ACV frame could be a DC one. */
static volatile bool meter_fn_confirmed;

void meter_data_set_function_confirmed(bool confirmed)
{
    meter_fn_confirmed = confirmed;
}

#ifdef METER_DATA_HOST_TESTS
static meter_data_test_hook_fn meter_data_test_hook;
#endif

static void meter_data_barrier(void)
{
    __asm volatile ("" ::: "memory");
}

static void meter_writer_lock_acquire(void)
{
    while (__sync_lock_test_and_set(&meter_writer_lock, 1U) != 0U) {
    }
    meter_data_barrier();
}

static void meter_writer_lock_release(void)
{
    meter_data_barrier();
    __sync_lock_release(&meter_writer_lock);
}

static void meter_reading_write_begin(void)
{
    meter_reading_seq++;
    meter_data_barrier();
}

static void meter_reading_write_end(void)
{
    meter_data_barrier();
    meter_reading_seq++;
}

#ifdef METER_DATA_HOST_TESTS
void meter_data_test_set_hook(meter_data_test_hook_fn hook)
{
    meter_data_test_hook = hook;
}

static void meter_data_test_call_hook(meter_data_test_hook_point_t point)
{
    if (meter_data_test_hook != NULL) {
        meter_data_test_hook(point);
    }
}
#endif

typedef struct {
    uint8_t stock_mode;
    uint8_t variant;
    uint8_t format;
    uint8_t dc_state;
    uint8_t display_cmd;
    uint8_t unit_index;
    uint8_t composite_index;
} meter_stock_fsm_t;

static meter_stock_fsm_t meter_stock_fsm;

static void meter_record_history(void)
{
    meter_frame_history_t *h = &meter_frame_history[meter_frame_history_head];
    const meter_reading_t *r = &meter_reading;

    h->update_count = r->update_count;
    h->submode = r->submode;
    h->result_class = (uint8_t)r->result_class;
    h->decimal_pos = r->decimal_pos;
    h->unit_variant = r->unit_variant;
    h->status = r->dbg_frame[7];
    h->flags = r->dbg_frame[6];
    h->meas_flags = r->dbg_frame[8];
    h->additional_status = r->dbg_frame[9];
    h->extra = ((uint16_t)r->dbg_frame[10] << 8) | r->dbg_frame[11];
    h->aux_freq_hz_i10 = (uint16_t)(r->aux_freq_hz * 10.0f + 0.5f);
    h->expected_frame_family = r->expected_frame_family;
    h->observed_frame_family = r->observed_frame_family;
    h->reject_reason = r->reject_reason;
    h->bcd_value = r->bcd_value;
    strncpy(h->display_str, r->display_str, sizeof(h->display_str) - 1);
    h->display_str[sizeof(h->display_str) - 1] = '\0';
    h->unit_suffix = r->unit_suffix ? r->unit_suffix : "";
    memcpy(h->frame, r->dbg_frame, sizeof(h->frame));
    memcpy(h->raw_digits, r->dbg_raw_digits, sizeof(h->raw_digits));

    meter_frame_history_head++;
    if (meter_frame_history_head >= METER_FRAME_HISTORY_LEN) {
        meter_frame_history_head = 0;
    }
    if (meter_frame_history_count < METER_FRAME_HISTORY_LEN) {
        meter_frame_history_count++;
    }
}

static uint16_t meter_aux_freq_i10(const meter_reading_t *r)
{
    if (r->aux_freq_hz <= 0.0f) return 0;
    return (uint16_t)(r->aux_freq_hz * 10.0f + 0.5f);
}

#define METER_FINISH_FRAME() do { \
    r->valid = true; \
    r->update_count++; \
    if (old_valid != r->valid || old_submode != r->submode || \
        old_result_class != r->result_class || old_bcd_value != r->bcd_value || \
        old_decimal_pos != r->decimal_pos || old_negative != r->negative || \
        old_unit_variant != r->unit_variant || old_aux_freq_i10 != meter_aux_freq_i10(r) || \
        old_continuity_beep != r->continuity_beep || \
        strcmp(old_display_str, r->display_str) != 0 || \
        strcmp(old_unit_suffix, r->unit_suffix ? r->unit_suffix : "") != 0) { \
        r->display_update_count++; \
    } \
    meter_record_history();     /* inside the seqlock: see meter_data_recent_dc_mv */ \
    meter_reading_write_end(); \
    meter_writer_lock_release(); \
} while (0)

#define METER_REJECT_FRAME() do { \
    r->value = 0.0f; \
    r->bcd_value = 0; \
    memset(r->digits, 0, sizeof(r->digits)); \
    r->decimal_pos = 0; \
    r->negative = false; \
    strcpy(r->display_str, "---"); \
    r->unit_suffix = ""; \
    r->unit_variant = 0; \
    r->bar_fraction = 0.0f; \
    r->aux_freq_hz = 0.0f; \
    r->result_class = METER_RESULT_NONE; \
    r->continuity_beep = false; \
    r->valid = false; \
    r->update_count++; \
    if (old_valid != r->valid || old_submode != r->submode || \
        old_result_class != r->result_class || old_bcd_value != r->bcd_value || \
        old_decimal_pos != r->decimal_pos || old_negative != r->negative || \
        old_unit_variant != r->unit_variant || old_aux_freq_i10 != meter_aux_freq_i10(r) || \
        old_continuity_beep != r->continuity_beep || \
        strcmp(old_display_str, r->display_str) != 0 || \
        strcmp(old_unit_suffix, r->unit_suffix ? r->unit_suffix : "") != 0) { \
        r->display_update_count++; \
    } \
    meter_record_history();     /* inside the seqlock: see meter_data_recent_dc_mv */ \
    meter_reading_write_end(); \
    meter_writer_lock_release(); \
} while (0)

static void meter_clear_payload(meter_reading_t *r)
{
    r->value = 0.0f;
    r->bcd_value = 0;
    memset(r->digits, 0, sizeof(r->digits));
    r->decimal_pos = 0;
    r->negative = false;
    r->unit_suffix = "";
    r->unit_variant = 0;
    r->bar_fraction = 0.0f;
    r->aux_freq_hz = 0.0f;
    r->continuity_beep = false;
}

/* ═══════════════════════════════════════════════════════════════════
 * BCD Nibble Lookup
 *
 * The FPGA contains a meter IC core (likely FS9922 or similar Chinese
 * multimeter ASIC) that outputs 7-segment LCD drive signals rather
 * than clean BCD. The cross-byte nibble pairs encode which LCD
 * segments are lit, using this scrambled bit mapping:
 *
 *   input bit 0 → segment d (bottom)
 *   input bit 1 → segment c (lower right)
 *   input bit 2 → segment g (middle bar)
 *   input bit 3 → segment b (upper right)
 *   input bit 4 → (unused, masked off by AND 0xEF)
 *   input bit 5 → segment e (lower left)
 *   input bit 6 → segment f (upper left)
 *   input bit 7 → segment a (top)
 *
 * The stock firmware reverses this encoding back to digit values
 * using a function with TBB/TBH jump tables. This lookup table is
 * the equivalent, extracted by simulating the stock lookup for all 256
 * input values against the V1.2.0 firmware binary.
 *
 * Output codes: 0-9 = BCD digits, 0x0A = OL_hi, 0x0B = OL_lo,
 *   0x0C/0x0D/0x0E/0x0F = special, 0x10 = blank, 0x11 = partial,
 *   0x12 = continuity, 0x13 = mode change, 0x14 = special,
 *   0xFF = invalid/unmapped.
 *
 * Since bit 4 is masked, rows 0x1n and 0x0n are identical, etc.
 * ═══════════════════════════════════════════════════════════════════ */

static const uint8_t bcd_lookup[256] = {
    0x10, 0xFF, 0xFF, 0xFF, 0x0F, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,  /* 0x00-0x0F */
    0x10, 0xFF, 0xFF, 0xFF, 0x0F, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,  /* 0x10-0x1F */
    0xFF, 0xFF, 0xFF, 0x0B, 0x14, 0xFF, 0xFF, 0x0D, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,  /* 0x20-0x2F */
    0xFF, 0xFF, 0xFF, 0x0B, 0x14, 0xFF, 0xFF, 0x0D, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,  /* 0x30-0x3F */
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x04, 0xFF,  /* 0x40-0x4F */
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x04, 0xFF,  /* 0x50-0x5F */
    0xFF, 0x0E, 0xFF, 0xFF, 0xFF, 0x0C, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,  /* 0x60-0x6F */
    0xFF, 0x0E, 0xFF, 0xFF, 0xFF, 0x0C, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,  /* 0x70-0x7F */
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x07, 0xFF, 0xFF, 0xFF, 0xFF, 0x03,  /* 0x80-0x8F */
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x07, 0xFF, 0xFF, 0xFF, 0xFF, 0x03,  /* 0x90-0x9F */
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x02, 0xFF, 0xFF,  /* 0xA0-0xAF */
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x02, 0xFF, 0xFF,  /* 0xB0-0xBF */
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x05, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x09,  /* 0xC0-0xCF */
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x05, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x09,  /* 0xD0-0xDF */
    0xFF, 0x11, 0xFF, 0xFF, 0xFF, 0x13, 0xFF, 0x06, 0xFF, 0xFF, 0xFF, 0x00, 0x12, 0xFF, 0x0A, 0x08,  /* 0xE0-0xEF */
    0xFF, 0x11, 0xFF, 0xFF, 0xFF, 0x13, 0xFF, 0x06, 0xFF, 0xFF, 0xFF, 0x00, 0x12, 0xFF, 0x0A, 0x08   /* 0xF0-0xFF */
};

static uint8_t bcd_nibble_lookup(uint8_t combined)
{
    return bcd_lookup[combined];
}

/* ═══════════════════════════════════════════════════════════════════
 * Decimal point placement per sub-mode
 *
 * Based on the result formatting switch in meter_data_processor:
 *   Sub-mode 0 (DC V):   X.XXX  → decimal at position 1 (after 1st digit)
 *   Sub-mode 1 (AC V):   XX.XX  → decimal at position 2
 *   Sub-mode 2 (DC mA):  XX.XX  → decimal at position 2
 *   Sub-mode 3 (DC A):   X.XXX  → decimal at position 1
 *   Sub-mode 4 (AC mA):  XX.XX  → decimal at position 2
 *   Sub-mode 5 (local AC A policy): X.XXX → decimal at position 1
 *   Sub-mode 6 (Ohm):    X.XXX  → decimal at position 1
 *   Sub-mode 7 (Cont):   XXX.X  → decimal at position 3
 *   Sub-mode 8 (Diode):  X.XXX  → decimal at position 1
 *   Sub-mode 9 (Cap):    XX.XX  → decimal at position 2
 *   Sub-mode 10 (Temp):  XXX.X   → decimal at position 3
 *
 * The actual decimal position is driven later by the stock-like formatter
 * state. These entries are local fallbacks for invalid/uncharacterized paths;
 * do not promote them to range truth without stock disassembly or bench traces.
 * ═══════════════════════════════════════════════════════════════════ */

/* Default decimal position per submode (index 0 = no decimal, 1-3 = after nth digit).
 * These are fallback display positions. The normal parser path below uses
 * stock display-state fields before formatting, and DCV then applies the
 * recovered per-frame voltage range hint. Current range splits, local AC A,
 * and the cap/temp split remain local UI policy unless the stock FSM or live
 * evidence proves a narrower hardware state.
 *
 * Bench/stock references:
 *   DCV (0): stock frame-bit class metadata selects decimal scaling; the
 *       visually observed 0.200 V -> 0.4366 V mismatch is unresolved
 *       frontend/range/calibration evidence, not a fallback decimal tweak
 *   ACV (1): stock frame[7] display format, broader AC sweep still needed
 *   Resistance (6): 20k range, raw 9899 → 98.99 kΩ, decimal after digit 2
 *   Continuity (7): 200Ω range, raw 16 → 1.6 Ω, decimal after digit 3
 *   Diode (8): 2V range, raw 623 → 0.623 V, decimal after digit 1
 *   Capacitance (9): 200nF range, raw 1034 → 103.4 nF, decimal after digit 3
 *   Temperature (10): stock extended family, raw 248 → 24.8 C, decimal after digit 3
 */
static const uint8_t default_decimal_pos[11] = {
    1,  /* 0: DCV       — 9.899 V */
    2,  /* 1: ACV       — 98.99 V */
    2,  /* 2: DCA (mA)  — 98.99 mA */
    1,  /* 3: DCA (A)   — 9.899 A */
    2,  /* 4: ACA (mA)  — 98.99 mA */
    1,  /* 5: local AC A policy over stock ACA slot */
    2,  /* 6: Resistance— 98.99 kΩ */
    3,  /* 7: Continuity— 198.9 Ω */
    1,  /* 8: Diode     — 0.623 V */
    3,  /* 9: Capacitance— 198.9 nF */
    3,  /* 10: Temp     — 24.8 C */
};

/* Full-scale values per sub-mode (for bar graph calculation) */
static const float bar_full_scale[11] = {
    20.0f,    /* DC V: 20V */
    200.0f,   /* AC V: 200V */
    200.0f,   /* DC mA: 200mA */
    10.0f,    /* DC A: 10A */
    200.0f,   /* AC mA: 200mA */
    10.0f,    /* AC A: 10A */
    20.0f,    /* Ohm: 20kOhm */
    200.0f,   /* Cont: 200 Ohm */
    2.0f,     /* Diode: 2V */
    200.0f,   /* Cap: 200nF */
    100.0f,   /* Temp: 100 C */
};

/* Resistance band boundary.
 *
 * Stock-visible frame metadata separates at least two resistance regimes:
 *   frame[6] upper nibble 0: low-Ohm band, factory coefficient unresolved
 *   frame[6] upper nibble 4: kOhm band, raw counts are already Ohm and need
 *                            only the unit shift bcd_value * 0.001 kOhm
 *
 * A prior branch used a one-unit bench factor for the low-Ohm band. That made
 * one resistor look right but violated the stock-evidence rule used for the
 * DMM state machine: if a physical coefficient is not recovered from
 * stock/W25Q/H2 evidence, do not invent it. Low-Ohm normal frames therefore
 * fail closed until the factory calibration source is recovered. Continuity
 * marker frames are handled earlier as a distinct stock frame family.
 */
#define METER_KOHM_UNIT_FACTOR  0.001f

typedef struct {
    uint8_t class_id;
    uint8_t display_decimal_pos;
    float divisor;
} dcv_stock_class_t;

static const dcv_stock_class_t dcv_stock_classes[] = {
    { 4, 1, 10000.0f },
    { 3, 1, 1000.0f  },
    { 2, 2, 100.0f   },
    { 1, 3, 10.0f    },
    { 0, 0, 1.0f     },
};

/* ═══════════════════════════════════════════════════════════════════
 * 4-digit float → string formatter (newlib-nano has no %f support)
 *
 * Writes the positive value `v` into `s` as a 4-significant-digit
 * decimal with the decimal point placed for maximum precision.
 * Caller is responsible for the leading sign. Buffer must have room
 * for up to 6 chars + null terminator.
 * ═══════════════════════════════════════════════════════════════════ */

static void format_4digit_unsigned(float v, char *s)
{
    int whole, frac, dp;

    if (v < 10.0f) {
        /* 0.000 - 9.999 → "X.XXX" */
        whole = (int)v;
        frac  = (int)((v - (float)whole) * 1000.0f + 0.5f);
        if (frac >= 1000) { whole++; frac = 0; }
        dp = 3;
    } else if (v < 100.0f) {
        /* 10.00 - 99.99 → "XX.XX" */
        whole = (int)v;
        frac  = (int)((v - (float)whole) * 100.0f + 0.5f);
        if (frac >= 100) { whole++; frac = 0; }
        dp = 2;
    } else if (v < 1000.0f) {
        /* 100.0 - 999.9 → "XXX.X" */
        whole = (int)v;
        frac  = (int)((v - (float)whole) * 10.0f + 0.5f);
        if (frac >= 10) { whole++; frac = 0; }
        dp = 1;
    } else {
        /* 1000 - 9999 → "XXXX" (clamped) */
        whole = (int)(v + 0.5f);
        if (whole > 9999) whole = 9999;
        frac  = 0;
        dp    = 0;
    }

    int pos = 0;
    if (whole >= 1000) s[pos++] = (char)('0' + (whole / 1000) % 10);
    if (whole >= 100)  s[pos++] = (char)('0' + (whole / 100)  % 10);
    if (whole >= 10)   s[pos++] = (char)('0' + (whole / 10)   % 10);
    s[pos++] = (char)('0' + whole % 10);

    if (dp > 0) {
        s[pos++] = '.';
        if (dp == 3) {
            s[pos++] = (char)('0' + (frac / 100) % 10);
            s[pos++] = (char)('0' + (frac / 10)  % 10);
            s[pos++] = (char)('0' + (frac % 10));
        } else if (dp == 2) {
            s[pos++] = (char)('0' + (frac / 10) % 10);
            s[pos++] = (char)('0' + (frac % 10));
        } else {
            s[pos++] = (char)('0' + (frac % 10));
        }
    }
    s[pos] = '\0';
}

/* ═══════════════════════════════════════════════════════════════════
 * Unit suffix table
 *
 * Indexed by [local submode][local unit_variant]. Stock display evidence is
 * narrower than this UI table: `meter_fsm_deep_dive.md` and full_decompile.c
 * prove DCA formatter indices 4 (mA) and 3 (A), while ACA case 3 proves index
 * 5 (mA-like). No inspected stock path proves a uA selector/range or a
 * separate AC A formatter. The local variants therefore document UI intent and keep stale
 * voltage/current data visibly separated; they must not be used as proof of an
 * unresolved hardware range state.
 *
 * Strings are ASCII-only so the font renderer doesn't need Greek mu/ohm
 * glyphs. Stock formatter writes DAT_20001026 indices, and the corrected
 * stock-runtime lookup at 0x0804C40C (file offset 0x4540C in the 0x08007000
 * APP image) recovers the unit suffix pointer table. The text below keeps the
 * local ASCII rendering policy while staying aligned with those stock slots.
 * ═══════════════════════════════════════════════════════════════════ */

static const char * const unit_suffix_table[11][3] = {
    /*                v0       v1       v2    */
    /* 0 DCV      */ { "V",    "mV",    "mV"   },
    /* 1 ACV      */ { "V",    "mV",    "mV"   },
    /* 2 DCA(mA)  */ { "mA",   "mA",    "mA"   },
    /* 3 DCA(A)   */ { "A",    "A",     "A"    },
    /* 4 ACA(mA)  */ { "mA",   "mA",    "mA"   },
    /* 5 local AC A */ { "A",  "A",     "A"    },
    /* 6 Ohm      */ { "Ohm",  "kOhm",  "MOhm" },
    /* 7 Cont     */ { "Ohm",  "Ohm",   "Ohm"  },
    /* 8 Diode    */ { "V",    "V",     "V"    },
    /* 9 Cap      */ { "nF",   "uF",    "uF"   },
    /* 10 Temp    */ { "C",    "C",     "F"    },
};

static uint8_t stock_mode_from_ui_submode(uint8_t submode)
{
    return fpga_meter_stock_mode_for_submode(submode);
}

static void meter_stock_fsm_reset(uint8_t stock_mode)
{
    memset(&meter_stock_fsm, 0, sizeof(meter_stock_fsm));
    meter_stock_fsm.stock_mode = stock_mode;
    meter_stock_fsm.variant = 1U;
    meter_stock_fsm.dc_state = (stock_mode == 0) ? 1U : 0U;
}

static bool frame_has_voltage_payload_marker(const volatile uint8_t *frame)
{
    /* Stock USART2 DMM frames carry voltage family metadata in frame[8].
     * The recovered confident voltage marker is low bits `0x02`; bit 7 is the
     * highest-priority stock decimal-class bit, not sufficient family evidence
     * by itself. The live low-DCV false positives that triggered this pass were
     * bare `0x80` class-bit frames, while good low-DCV captures use `0x82`
     * (family marker plus class bit). Treating `0x80` alone as volts turns
     * wrong-family/special producer state into plausible DC readings. */
    if (frame[9] != 0x00) {
        return false;
    }
    return (frame[8] & 0x7FU) == 0x02U;
}

static bool raw_digits_are_continuity_marker(const uint8_t raw_digits[4])
{
    return raw_digits[1] == 0x12 && raw_digits[2] == 0x0A &&
           raw_digits[3] == 5;
}

static bool raw_digits_are_all_bcd(const uint8_t raw_digits[4])
{
    return raw_digits[0] <= 9 && raw_digits[1] <= 9 &&
           raw_digits[2] <= 9 && raw_digits[3] <= 9;
}

static uint8_t observed_frame_family(uint8_t expected_family,
                                     const volatile uint8_t *frame)
{
    if (fpga_meter_frame_family_has_stock_marker(
            (uint8_t)FPGA_METER_FRAME_FAMILY_VOLTAGE) &&
        frame_has_voltage_payload_marker(frame)) {
        /* A diode test IS a voltage measurement on this SoC: it carries the
         * voltage marker, and frame[6]'s upper nibble -- an annunciator
         * field, outside the digit nibbles -- says which function. 8 = diode
         * on every diode frame we have (unit #1 1N4007 0x8B and red LED 0x8F
         * against a DMC100, 2026-10-05; unit #2's open-diode frame 0x80,
         * EXP-206), 0 on every DC-volts frame. Until 2026-10-05 all diode
         * frames were classified VOLTAGE and rejected in diode mode, which
         * EXP-206 had marked "the expected negative" with no diode on the
         * leads. Classifying by the annunciator keeps the stale-frame guard
         * both ways: a DCV frame in diode mode, or a diode frame in DCV mode,
         * is still the wrong family. */
        if ((frame[6] & 0xF0U) == 0x80U)
            return (uint8_t)FPGA_METER_FRAME_FAMILY_DIODE;
        return (uint8_t)FPGA_METER_FRAME_FAMILY_VOLTAGE;
    }
    return expected_family;
}

static bool voltage_frame_missing_required_marker(const meter_reading_t *r,
                                                  const volatile uint8_t *frame)
{
    /*
     * Live low-DCV failure boundary:
     * 5A A5 CC 47 FE EB 47 20 00 00 01 3C repeatedly decoded to a confident
     * 154 V reading even though frame[8]/frame[9] carried no stock-visible
     * voltage metadata. Stock evidence and fixtures expose confident voltage
     * payloads as frame[8]=0x02 or 0x82 with frame[9]=0; bare 0x80 only proves
     * the class-4 decimal exponent if the frame is already voltage-family. A
     * voltage-mode frame without the low-bit marker is an upstream
     * producer/apply/calibration problem, not a decoder default; fail closed so
     * wrong-family frames cannot masquerade as sane DCV/ACV readings.
     */
    return r->expected_frame_family == FPGA_METER_FRAME_FAMILY_VOLTAGE &&
           !frame_has_voltage_payload_marker(frame);
}

static bool dcv_frame_has_unresolved_status20(const meter_reading_t *r,
                                              const volatile uint8_t *frame)
{
    /*
     * DCV producer/apply failure boundary:
     * multiple live low-input failures carried frame[7]=0x20/0x24 and either no
     * voltage marker or the weak 0x82 marker, then decoded to confident but
     * physically impossible DCV values such as 0.4366 V at a visible 0.200 V
     * source/load. Stock formatter evidence shows bit 5 drives DCV display state
     * transitions; it does not prove this frame is a settled DC voltage payload.
     * Until a stock xref ties status bit 5 to a valid DCV producer state, fail
     * closed instead of treating this transitional state as measurement data.
     */
    return r->expected_frame_family == FPGA_METER_FRAME_FAMILY_VOLTAGE &&
           r->submode == 0 &&
           (frame[7] & 0x20U) != 0;
}

static void meter_sync_stock_fsm_debug(meter_reading_t *r);
static void meter_stock_fsm_apply(uint8_t ui_submode,
                                  const volatile uint8_t *frame,
                                  const uint8_t raw_digits[4]);

static bool frame_has_zero_detect_status(const volatile uint8_t *frame)
{
    /*
     * Stock DMM RX notes identify frame[7].3 as the zero-detect /
     * very-low-value indicator seen with shorted probes.  Use it only as a
     * terminal short/zero state in modes where zero is physically unambiguous;
     * it is not voltage-family evidence, AC evidence, or a range multiplier.
     */
    return (frame[7] & 0x08U) != 0;
}

static bool raw_digits_are_blank_or_zero(const uint8_t raw_digits[4])
{
    for (uint8_t i = 0; i < 4; i++) {
        if (raw_digits[i] != 0x10U && raw_digits[i] != 0U) {
            return false;
        }
    }
    return true;
}

static bool raw_digits_match_zero_detect_dcv_signature(const uint8_t raw_digits[4])
{
    return raw_digits[0] == 0x10U && raw_digits[1] == 0U &&
           raw_digits[2] == 4U && raw_digits[3] == 7U;
}

static bool raw_digits_match_zero_detect_passive_signature(const uint8_t raw_digits[4])
{
    return raw_digits[0] == 0x10U && raw_digits[1] == 0U &&
           raw_digits[2] == 7U && raw_digits[3] == 6U;
}

static bool zero_detect_signature_is_trusted(uint8_t submode,
                                             const uint8_t raw_digits[4])
{
    if (raw_digits_are_blank_or_zero(raw_digits)) {
        return true;
    }

    if (submode == 0) {
        return raw_digits_match_zero_detect_dcv_signature(raw_digits);
    }

    if (submode == 2 || submode == 3 || submode == 6 ||
        submode == 7 || submode == 8 || submode == 9) {
        return raw_digits_match_zero_detect_passive_signature(raw_digits);
    }

    return false;
}

static bool submode_accepts_zero_detect_short(uint8_t submode)
{
    return submode == 0 || submode == 2 || submode == 3 ||
           submode == 6 || submode == 7 || submode == 8 || submode == 9;
}

static void finish_zero_detect_short(meter_reading_t *r, uint8_t submode,
                                     const volatile uint8_t *frame)
{
    meter_clear_payload(r);
    r->valid = true;
    r->reject_reason = METER_REJECT_NONE;
    r->bcd_value = 0;
    r->digits[0] = 0;
    r->digits[1] = 0;
    r->digits[2] = 0;
    r->digits[3] = 0;

    if (submode == 0) {
        r->result_class = METER_RESULT_NORMAL;
        r->decimal_pos = 1;
        r->unit_suffix = "V";
        strcpy(r->display_str, "0.000");
    } else if (submode == 2) {
        r->result_class = METER_RESULT_NORMAL;
        r->decimal_pos = 2;
        r->unit_suffix = "mA";
        strcpy(r->display_str, "0.00");
    } else if (submode == 3) {
        r->result_class = METER_RESULT_NORMAL;
        r->decimal_pos = 1;
        r->unit_suffix = "A";
        strcpy(r->display_str, "0.000");
    } else if (submode == 8) {
        r->result_class = METER_RESULT_NORMAL;
        r->decimal_pos = 1;
        r->unit_suffix = "V";
        strcpy(r->display_str, "0.000");
    } else if (submode == 9) {
        r->result_class = METER_RESULT_NORMAL;
        r->decimal_pos = 3;
        r->unit_suffix = "nF";
        strcpy(r->display_str, "0.0");
    } else {
        r->result_class = (submode == 7) ? METER_RESULT_CONTINUITY
                                         : METER_RESULT_NORMAL;
        r->decimal_pos = 3;
        r->unit_suffix = "Ohm";
        r->continuity_beep = (submode == 7);
        strcpy(r->display_str, (submode == 7) ? "CONT" : "0.0");
    }

    r->value = 0.0f;
    r->unit_variant = 0;
    r->bar_fraction = 0.0f;
    meter_stock_fsm_apply(submode, frame, r->dbg_raw_digits);
    meter_sync_stock_fsm_debug(r);
}

static bool ui_submode_is_small_current(uint8_t ui_submode)
{
    return ui_submode == 2 || ui_submode == 4;
}

static bool ui_submode_is_large_current(uint8_t ui_submode)
{
    /* Local UI range split only. Stock slot 2 has DCA mA/A formatter evidence;
     * stock slot 3 currently has only ACA mA formatter evidence. */
    return ui_submode == 3 || ui_submode == 5;
}

static void meter_sync_stock_fsm_debug(meter_reading_t *r)
{
    r->stock_mode = meter_stock_fsm.stock_mode;
    r->stock_variant = meter_stock_fsm.variant;
    r->stock_format = meter_stock_fsm.format;
    r->stock_dc_state = meter_stock_fsm.dc_state;
    r->stock_display_cmd = meter_stock_fsm.display_cmd;
    r->stock_unit_index = meter_stock_fsm.unit_index;
    r->stock_composite_index = meter_stock_fsm.composite_index;
}

static void meter_stock_fsm_apply(uint8_t ui_submode,
                                  const volatile uint8_t *frame,
                                  const uint8_t raw_digits[4])
{
    uint8_t stock_mode = stock_mode_from_ui_submode(ui_submode);
    uint8_t flags = frame[6];
    uint8_t status = frame[7];
    uint8_t leading = raw_digits[0];
    uint8_t format_result = 0;

    if (meter_stock_fsm.stock_mode != stock_mode) {
        meter_stock_fsm_reset(stock_mode);
    }
    if (ui_submode_is_small_current(ui_submode)) {
        meter_stock_fsm.variant = 1U;
    } else if (ui_submode_is_large_current(ui_submode)) {
        meter_stock_fsm.variant = 2U;
    }

    /*
     * Stock formatter port.
     * full_decompile.c:2931..3009 computes DAT_20001026 (unit/display index)
     * and DAT_20001030 (composite decimal/template index) from stock mode,
     * frame[6], frame[7], and DAT_2000102e. The stock literal guard pins the
     * DCA formatter variant branch at 0x08002AFE/0x08002B54: DAT_2000102e == 1
     * selects unit index 4, while DAT_2000102e == 2 selects unit index 3 plus
     * the DAT_2000102f + 2 format offset. That proves formatter state only, not
     * a recovered physical current range writer. Local current submodes
     * therefore seed `variant` from UI range policy before entering the
     * stock-shaped cases: DC slot 2 has mA/A formatter evidence, while AC slot 3
     * currently has ACA mA evidence and a local AC A override.
     * This function must not decide exponent or mode from the raw BCD value;
     * all decisions come from active UI/stock mode plus frame flags.
     */
    switch (stock_mode) {
    case 0:
        if (meter_stock_fsm.dc_state != 0) {
            if (status & 0x20U) {
                meter_stock_fsm.variant = 0;
                meter_stock_fsm.format = (status & 0x04U) ? 2U : ((flags >> 6) & 1U);
                meter_stock_fsm.dc_state = 3;
            } else if (leading & 0x02U) {
                meter_stock_fsm.variant = 1;
                meter_stock_fsm.format = (uint8_t)(1U & (uint8_t)~status);
                meter_stock_fsm.dc_state = 1;
            } else if (leading & 0x01U) {
                meter_stock_fsm.variant = 2;
                meter_stock_fsm.format = (uint8_t)(2U & (uint8_t)~status);
                meter_stock_fsm.dc_state = 1;
            } else if (status & 0x08U) {
                meter_stock_fsm.variant = 2;
                meter_stock_fsm.format = (status & 0x04U) ? 2U : ((flags >> 6) & 1U);
            } else {
                meter_stock_fsm.variant = 0;
                meter_stock_fsm.format = 0;
            }
        }
        break;

    case 1:
        meter_stock_fsm.format = (status & 0x01U) ? 0U : 1U;
        break;

    case 2:
        if (meter_stock_fsm.variant == 1) {
            meter_stock_fsm.format = (status & 0x01U) ? 0U : 1U;
            format_result = 2;
        } else if (meter_stock_fsm.variant == 2) {
            meter_stock_fsm.format = 0;
            format_result = 2;
        }
        break;

    case 3:
        if (status & 0x04U) {
            meter_stock_fsm.format = 2;
        } else if (flags & 0x20U) {
            meter_stock_fsm.format = 1;
        } else {
            meter_stock_fsm.format = 0;
        }
        format_result = 3;
        break;

    case 4:
        if (flags & 0x40U) {
            meter_stock_fsm.format = 0;
            format_result = 4;
        } else if (flags & 0x20U) {
            meter_stock_fsm.format = 1;
            format_result = 3;
        } else {
            meter_stock_fsm.format = (status & 0x01U) ? 2U : 3U;
            format_result = 4;
        }
        break;

    case 5:
        meter_stock_fsm.format = (frame[9] == 0) ? 0U : 4U;
        format_result = 5;
        break;

    case 6:
    case 7:
        if (flags & 0x10U) {
            meter_stock_fsm.format = 0;
        } else {
            meter_stock_fsm.format = (status & 0x01U) ? 1U : 2U;
        }
        break;
    }

    switch (stock_mode) {
    case 0:
        if (meter_stock_fsm.dc_state == 0) {
            meter_stock_fsm.display_cmd = 0;
            meter_stock_fsm.composite_index = 0xFF;
            meter_stock_fsm.unit_index = 0;
        } else if (meter_stock_fsm.dc_state == 1) {
            meter_stock_fsm.display_cmd = meter_stock_fsm.variant;
            meter_stock_fsm.composite_index = meter_stock_fsm.format;
            if (meter_stock_fsm.variant == 1 || meter_stock_fsm.variant == 2) {
                meter_stock_fsm.unit_index = meter_stock_fsm.variant;
            }
        } else {
            meter_stock_fsm.display_cmd = (meter_stock_fsm.dc_state == 2 &&
                                          meter_stock_fsm.variant == 2) ? 3U : 5U;
            meter_stock_fsm.composite_index = meter_stock_fsm.format + 2U;
            meter_stock_fsm.unit_index = meter_stock_fsm.display_cmd;
        }
        break;

    case 1:
        meter_stock_fsm.display_cmd = meter_stock_fsm.variant;
        meter_stock_fsm.composite_index = meter_stock_fsm.format;
        if (meter_stock_fsm.variant == 1 || meter_stock_fsm.variant == 2) {
            meter_stock_fsm.unit_index = meter_stock_fsm.variant;
        }
        break;

    case 2:
        meter_stock_fsm.display_cmd = format_result;
        meter_stock_fsm.unit_index = (meter_stock_fsm.variant == 2) ? 3U : 4U;
        meter_stock_fsm.composite_index = meter_stock_fsm.format +
                                          ((meter_stock_fsm.variant == 2) ? 2U : 0U);
        break;

    case 3:
        meter_stock_fsm.display_cmd = format_result;
        meter_stock_fsm.unit_index = 5U;
        meter_stock_fsm.composite_index = meter_stock_fsm.format + 2U;
        break;

    case 4:
        meter_stock_fsm.display_cmd = format_result;
        meter_stock_fsm.unit_index = 6;
        meter_stock_fsm.composite_index = meter_stock_fsm.format + 5U;
        break;

    case 5:
        meter_stock_fsm.display_cmd = format_result;
        meter_stock_fsm.unit_index = 7;
        meter_stock_fsm.composite_index = meter_stock_fsm.format + 9U;
        break;

    case 6:
    case 7:
        meter_stock_fsm.display_cmd = (meter_stock_fsm.variant == 2) ? 9U : 8U;
        meter_stock_fsm.unit_index = (meter_stock_fsm.variant == 2) ? 9U : 8U;
        meter_stock_fsm.composite_index = meter_stock_fsm.format + 10U;
        break;
    }

    meter_sync_stock_fsm_debug(&meter_reading);
}

static const char *unit_suffix_from_stock(uint8_t ui_submode, uint8_t unit_index)
{
    /* Local overrides keep the selected UI range visible after the stock-like
     * formatter has established a matching current frame family. They are not
     * standalone evidence that the analog frontend entered a distinct AC A/uA
     * range; frontend validation must prove that separately. */
    if (ui_submode == 3 || ui_submode == 5) return "A";
    if (ui_submode == 1) return "V";
    if (ui_submode == 7) return "Ohm";
    if (ui_submode == 8) return "V";
    if (ui_submode == 9) return "nF";
    if (ui_submode == 10) return "C";

    switch (unit_index) {
    case 0:  return "V";
    case 1:  return "mV";
    case 2:  return "mV";
    case 3:  return "A";
    case 4:  return "mA";
    case 5:  return "mA";
    case 6:  return "Ohm";
    case 7:  return "Hz";
    case 8:  return "kOhm";
    case 9:  return "MOhm";
    case 10: return "kHz";
    case 11: return "MHz";
    default: break;
    }
    return (ui_submode < 11) ? unit_suffix_table[ui_submode][0] : "";
}

static uint8_t decimal_pos_from_stock(uint8_t ui_submode,
                                      const meter_stock_fsm_t *fsm)
{
    uint8_t fmt = fsm->format;

    switch (stock_mode_from_ui_submode(ui_submode)) {
    case 0:
    case 1:
        if (fmt == 0) return 1;
        if (fmt == 1) return 3;
        if (fmt == 2) return 2;
        return default_decimal_pos[ui_submode];
    case 2:
    case 3:
        if (ui_submode_is_large_current(ui_submode)) return 1;
        if (fsm->unit_index == 3) return 1;
        if (fmt >= 2) return 1;
        return 2;
    case 4:
        if (fsm->unit_index == 8 || fsm->unit_index == 9) return 2;
        if (fmt == 0) return 2;
        if (fmt == 1) return 1;
        if (fmt == 2) return 2;
        return 3;
    case 5:
        return (ui_submode == 9 || ui_submode == 10) ? 3U :
               (uint8_t)(fmt > 3 ? 3 : fmt);
    case 6:
    case 7:
        return (fmt == 0) ? 0U : ((fmt == 1) ? 1U : 3U);
    default:
        return (ui_submode < FPGA_METER_LOCAL_SUBMODE_COUNT) ?
               default_decimal_pos[ui_submode] : 0U;
    }
}

static uint8_t voltage_range_hint_from_stock_frame(const volatile uint8_t *frame)
{
    /*
     * Stock evidence: the V1.2.0 DMM RX analysis exposes an ordered set of
     * autonomous meter-frame voltage range bits. Raw full_decompile.c proves
     * the later DAT_2000102f/DAT_20001030 formatter, while the annotated RX
     * pass is the current source for this per-frame voltage exponent hint.
     * The bit priority is documented in reverse_engineering/analysis_v120/
     * meter_math_pipeline_annotated.c:
     * frame[8].7 -> class 4, frame[3].4 -> class 3, frame[4].4 -> class 2,
     * frame[5].4 -> class 1, otherwise class 0. Bytes 10..11 are not part of
     * this stock exponent decision; in live voltage frames they are only an
     * empirical auxiliary/frequency hint.
     */
    if (frame[8] & 0x80U) return 4;
    if (frame[3] & 0x10U) return 3;
    if (frame[4] & 0x10U) return 2;
    if (frame[5] & 0x10U) return 1;
    return 0;
}

static const dcv_stock_class_t *
dcv_stock_class_from_frame(const volatile uint8_t *frame)
{
    uint8_t class_id = voltage_range_hint_from_stock_frame(frame);

    for (unsigned i = 0; i < sizeof(dcv_stock_classes) / sizeof(dcv_stock_classes[0]); i++) {
        if (dcv_stock_classes[i].class_id == class_id) {
            return &dcv_stock_classes[i];
        }
    }

    return NULL;
}

static bool apply_stock_dcv_voltage_range_hint(meter_reading_t *r,
                                               uint8_t submode,
                                               const volatile uint8_t *frame)
{
    const dcv_stock_class_t *stock_class;

    /* ACV (submode 1) is the same voltage frame family with the same range
     * bits: unit #2, 2026-11-11, a 60 Hz square read "16320" + frame[8].7 ->
     * 1.6320 V, as DCV reads 1.6384 V on the same signal. Only with
     * frame[8].7: the other ranges' per-digit point bits rotate between
     * frames in ACV (230 V fixtures), so they keep the frame's own point. */
    if (submode != 0 && !(submode == 1 && (frame[8] & 0x80U))) {
        return false;
    }

    stock_class = dcv_stock_class_from_frame(frame);
    if (stock_class == NULL) {
        return false;
    }

    /*
     * The range entry is selected only from stock frame status bits, before
     * looking at the decoded digits. This mirrors the instrument contract:
     * the meter IC/front-end declares its active range in the 12-byte USART2
     * report, and the renderer converts the extended raw value by the matching
     * stock decimal exponent. This table is not a recognition table for
     * convenient bench values.
     */
    r->decimal_pos = stock_class->display_decimal_pos;
    r->unit_variant = 0;
    r->unit_suffix = "V";
    return true;
}

static void format_stock_decimal_value(int raw_value, uint8_t class_id,
                                       bool negative, char *s)
{
    int pos = 0;
    int divisor = 1;
    uint8_t decimals = class_id;

    if (negative) {
        s[pos++] = '-';
    }

    for (uint8_t i = 0; i < decimals; i++) {
        divisor *= 10;
    }

    int whole = raw_value / divisor;
    int frac = raw_value % divisor;

    if (whole >= 10000) s[pos++] = (char)('0' + (whole / 10000) % 10);
    if (whole >= 1000)  s[pos++] = (char)('0' + (whole / 1000) % 10);
    if (whole >= 100)   s[pos++] = (char)('0' + (whole / 100) % 10);
    if (whole >= 10)    s[pos++] = (char)('0' + (whole / 10) % 10);
    s[pos++] = (char)('0' + whole % 10);

    if (decimals > 0) {
        int place = divisor / 10;
        s[pos++] = '.';
        while (place > 0) {
            s[pos++] = (char)('0' + (frac / place) % 10);
            place /= 10;
        }
    }

    s[pos] = '\0';
}

static bool apply_stock_dcv_decimal_exponent(meter_reading_t *r,
                                             uint8_t submode,
                                             const volatile uint8_t *frame)
{
    const dcv_stock_class_t *stock_class;

    /* ACV (submode 1) is the same voltage frame family with the same range
     * bits: unit #2, 2026-11-11, a 60 Hz square read "16320" + frame[8].7 ->
     * 1.6320 V, as DCV reads 1.6384 V on the same signal. Only with
     * frame[8].7: the other ranges' per-digit point bits rotate between
     * frames in ACV (230 V fixtures), so they keep the frame's own point. */
    if (submode != 0 && !(submode == 1 && (frame[8] & 0x80U))) {
        return false;
    }

    stock_class = dcv_stock_class_from_frame(frame);
    if (stock_class == NULL) {
        return false;
    }

    /*
     * DCV value reconstruction.
     *
     * Stock V1.2.0 does two separate things in FUN_08036AC0:
     *   1. build raw = d0*1000 + d1*100 + d2*10 + d3, then add 10000.0f
     *      when frame[2].3 is set;
     *   2. choose a decimal exponent from frame[8].7, frame[3].4, frame[4].4,
     *      frame[5].4, or default, and divide the extended raw value by
     *      10^class.
     *
     * No stock-only evidence has a special one-point low-voltage coefficient.
     * Factory calibration may still exist in W25Q/SPI bulk data, but it is not
     * this display exponent table and must not be invented here.
     */
    float v = (float)r->bcd_value / stock_class->divisor;
    if (r->negative) v = -v;
    r->value = v;
    r->unit_variant = 0;
    r->unit_suffix = "V";
    format_stock_decimal_value(r->bcd_value, stock_class->class_id,
                               r->negative, r->display_str);

    float abs_v = v < 0.0f ? -v : v;
    float full_scale = (submode < 11) ? bar_full_scale[submode] : 1000.0f;
    r->bar_fraction = abs_v / full_scale;
    if (r->bar_fraction > 1.0f) r->bar_fraction = 1.0f;

    return true;
}

static bool frame_is_voltage_payload(uint8_t submode,
                                     const volatile uint8_t *frame)
{
    /* A voltage-marked frame outside the voltage functions is a stale DC/AC
     * frame from before a mode change -- UNLESS frame[6]'s annunciator says
     * it is a diode measurement (observed_frame_family above), in which case
     * it belongs to diode mode and frame_family_mismatch() decides. */
    return fpga_meter_frame_family_for_submode(submode) !=
           FPGA_METER_FRAME_FAMILY_VOLTAGE &&
           frame_has_voltage_payload_marker(frame) &&
           (frame[6] & 0xF0U) != 0x80U;
}

static bool frame_family_mismatch(const meter_reading_t *r)
{
    return !fpga_meter_frame_family_is_acceptable(r->expected_frame_family,
                                                  r->observed_frame_family);
}

static bool meter_submode_invalid(uint8_t submode)
{
    return !fpga_meter_submode_is_valid(submode);
}

static bool submode_requires_ac_evidence(uint8_t submode)
{
    return submode == 1 || submode == 4 || submode == 5;
}

static bool frame_extra_is_empirical_line_frequency_hint(uint16_t extra)
{
    return extra >= 45U && extra <= 65U;
}

static bool frame_has_ac_evidence(uint8_t submode,
                                  uint8_t status,
                                  uint16_t extra)
{
    (void)status;
    /*
     * AC confidence is deliberately narrower than the stock display-format
     * status byte. Live DCV frames at a visually confirmed 0.200 V can carry
     * frame[7]=0x24 while the source/load display is DC; treating bit 2 alone
     * as "AC present" lets ACV render a confident but false 436.x V. The stock
     * ACV formatter evidence only proves frame[7].0 as a decimal-format
     * selector. Until a stock xref proves a separate AC-valid flag, require the
     * empirical companion line-frequency hint and fail closed otherwise.
     */
    return submode_requires_ac_evidence(submode) &&
           frame_extra_is_empirical_line_frequency_hint(extra);
}

/* ═══════════════════════════════════════════════════════════════════
 * Format value into display string
 * ═══════════════════════════════════════════════════════════════════ */

/* Five-digit text: the leading digit (1 when bcd_value >= 10000, else 0) and
 * the four frame digits, with `decimals` digits after the point (0..4). Sets
 * display_str and value; the sign comes from r->negative. Integer-only
 * formatting: newlib-nano has no %f. */
static void format_5digit(meter_reading_t *r, uint8_t decimals)
{
    char *s = r->display_str;
    char digits[5];
    digits[0] = (char)('0' + (r->bcd_value >= 10000 ? 1 : 0));
    for (int i = 0; i < 4; i++) digits[i + 1] = (char)('0' + r->digits[i]);
    if (decimals > 4) decimals = 4;
    int point = 5 - (int)decimals;          /* index the point precedes */
    int first = 0;                          /* drop leading zeros before the point */
    while (first < point - 1 && digits[first] == '0') first++;
    int pos = 0;
    if (r->negative) s[pos++] = '-';
    for (int i = first; i < 5; i++) {
        if (i == point && decimals > 0) s[pos++] = '.';
        s[pos++] = digits[i];
    }
    s[pos] = '\0';
    float div = 1.0f;
    for (uint8_t i = 0; i < decimals; i++) div *= 10.0f;
    r->value = (float)r->bcd_value / div;
    if (r->negative) r->value = -r->value;
}

static void format_reading(meter_reading_t *r, uint8_t submode)
{
    char *s = r->display_str;
    int pos = 0;

    if (r->negative) {
        s[pos++] = '-';
    }

    uint8_t dec = r->decimal_pos;

    for (int i = 0; i < 4; i++) {
        if (i == (int)dec && dec > 0 && dec < 4) {
            s[pos++] = '.';
        }
        s[pos++] = '0' + r->digits[i];
    }
    s[pos] = '\0';

    /* Strip leading zeros (but keep at least one digit before decimal) */
    /* e.g., "0.623" stays, but "0047" becomes "47" and "00.17" becomes "0.17" */
    {
        int start = r->negative ? 1 : 0;
        int point = start;
        while (point < pos && s[point] != '.') {
            point++;
        }
        int first_nonzero = start;
        while (first_nonzero < point - 1 && s[first_nonzero] == '0') {
            first_nonzero++;
        }
        if (first_nonzero > start) {
            memmove(s + start, s + first_nonzero, pos - first_nonzero + 1);
        }
    }

    /* Calculate float value from BCD */
    float divisor = 1.0f;
    for (int i = 0; i < (4 - (int)dec); i++) {
        divisor *= 10.0f;
    }
    r->value = (float)r->bcd_value / divisor;
    if (r->negative) r->value = -r->value;

    /* Bar graph fraction */
    float abs_val = r->value < 0 ? -r->value : r->value;
    float full_scale = (submode < 11) ? bar_full_scale[submode] : 1000.0f;
    r->bar_fraction = abs_val / full_scale;
    if (r->bar_fraction > 1.0f) r->bar_fraction = 1.0f;
}

/* ═══════════════════════════════════════════════════════════════════
 * Public API
 * ═══════════════════════════════════════════════════════════════════ */

void meter_data_init(void)
{
    meter_fn_confirmed = false;
    meter_reading_seq = 0;
    meter_writer_lock = 0;
    memset(&meter_reading, 0, sizeof(meter_reading));
    memset(&meter_stock_fsm, 0, sizeof(meter_stock_fsm));
    memset(meter_frame_history, 0, sizeof(meter_frame_history));
    memset(meter_f6_history, 0, sizeof(meter_f6_history));
    strcpy(meter_reading.display_str, "---");
    meter_reading.unit_suffix = "";  /* Never NULL — UI can render directly. */
    meter_reading.unit_variant = 0;
    meter_f6_history_count = 0;
    meter_frame_history_count = 0;
    meter_frame_history_head = 0;
    meter_stock_fsm.stock_mode = 0xFF;
}

bool meter_data_snapshot(meter_reading_t *out)
{
    if (out == NULL) return false;

    for (int attempt = 0; attempt < 8; attempt++) {
        uint32_t before = meter_reading_seq;
        meter_data_barrier();
        if ((before & 1U) != 0U) continue;

        *out = meter_reading;

        meter_data_barrier();
        uint32_t after = meter_reading_seq;
        if (before == after && (after & 1U) == 0U) return true;
    }

    return false;
}

/* "-0.0009" -> -0.0009. By hand: strtof costs 16 KB of flash. */
static bool parse_decimal(const char *p, float *out)
{
    bool neg = false, digits = false;
    int32_t v = 0, div = 1;
    if (*p == '-' || *p == '+') neg = (*p++ == '-');
    for (; *p >= '0' && *p <= '9'; p++) { v = v * 10 + (*p - '0'); digits = true; }
    if (*p == '.')
        for (p++; *p >= '0' && *p <= '9' && div < 100000000; p++) {
            v = v * 10 + (*p - '0'); div *= 10; digits = true;
        }
    if (!digits) return false;
    *out = (neg ? -(float)v : (float)v) / (float)div;
    return true;
}

uint8_t meter_data_recent_dc_mv(float *mv, uint8_t max)
{
    char str[METER_FRAME_HISTORY_LEN][16];
    const char *unit[METER_FRAME_HISTORY_LEN];
    uint8_t n = 0;
    if (max > METER_FRAME_HISTORY_LEN) max = METER_FRAME_HISTORY_LEN;

    for (int attempt = 0; attempt < 8; attempt++) {
        uint32_t before = meter_reading_seq;
        meter_data_barrier();
        if ((before & 1U) != 0U) continue;

        uint8_t count = meter_frame_history_count;
        if (count > max) count = max;
        n = 0;
        for (uint8_t k = 0; k < count; k++) {
            const meter_frame_history_t *h = &meter_frame_history[
                (meter_frame_history_head + METER_FRAME_HISTORY_LEN - 1U - k) % METER_FRAME_HISTORY_LEN];
            if (h->submode != 0) break;
            memcpy(str[n], h->display_str, sizeof str[n]);
            str[n][sizeof str[n] - 1] = '\0';
            unit[n] = h->unit_suffix;
            n++;
        }

        meter_data_barrier();
        uint32_t after = meter_reading_seq;
        if (before == after && (after & 1U) == 0U) break;
        n = 0;
    }

    uint8_t k;
    for (k = 0; k < n; k++) {
        float v;
        if (!unit[k] || !parse_decimal(str[k], &v)) break;  /* "---", "OL" */
        if (strcmp(unit[k], "V") == 0)       mv[k] = v * 1000.0f;
        else if (strcmp(unit[k], "mV") == 0) mv[k] = v;
        else break;
    }
    return k;
}

void meter_data_invalidate(uint8_t submode)
{
    meter_reading_t *r = &meter_reading;

    meter_writer_lock_acquire();
    meter_reading_write_begin();
#ifdef METER_DATA_HOST_TESTS
    meter_data_test_call_hook(METER_DATA_TEST_HOOK_INVALIDATE_AFTER_WRITE_BEGIN);
#endif
    r->value = 0.0f;
    r->bcd_value = 0;
    memset(r->digits, 0, sizeof(r->digits));
    r->decimal_pos = 0;
    r->negative = false;
    strcpy(r->display_str, "---");
    r->unit_suffix = "";
    r->unit_variant = 0;
    r->bar_fraction = 0.0f;
    r->aux_freq_hz = 0.0f;
    r->result_class = METER_RESULT_NONE;
    r->is_ac = false;
    r->is_auto_range = false;
    r->is_hold = false;
    r->submode = submode;
    r->probe_type = 0;
    r->range_indicator = 0;
    r->range_cmd = 0;
    r->continuity_beep = false;
    r->valid = false;
    r->expected_frame_family =
        (uint8_t)fpga_meter_frame_family_for_submode(submode);
    r->observed_frame_family = r->expected_frame_family;
    r->reject_reason = METER_REJECT_NONE;
    r->display_update_count++;
    memset(r->dbg_frame, 0, sizeof(r->dbg_frame));
    memset(r->dbg_nibbles, 0, sizeof(r->dbg_nibbles));
    memset(r->dbg_raw_digits, 0, sizeof(r->dbg_raw_digits));

    meter_stock_fsm_reset(stock_mode_from_ui_submode(submode));
    meter_sync_stock_fsm_debug(r);
    r->update_count++;
    meter_reading_write_end();
    meter_writer_lock_release();
}

void meter_data_process_frame(const volatile uint8_t *frame, uint8_t submode)
{
    meter_reading_t *r = &meter_reading;

    /* Validate header */
    if (frame[0] != 0x5A || frame[1] != 0xA5) return;

    meter_writer_lock_acquire();
    bool old_valid = r->valid;
    uint8_t old_submode = r->submode;
    meter_result_class_t old_result_class = r->result_class;
    int old_bcd_value = r->bcd_value;
    uint8_t old_decimal_pos = r->decimal_pos;
    bool old_negative = r->negative;
    uint8_t old_unit_variant = r->unit_variant;
    uint16_t old_aux_freq_i10 = meter_aux_freq_i10(r);
    bool old_continuity_beep = r->continuity_beep;
    char old_display_str[sizeof(r->display_str)];
    char old_unit_suffix[12];
    strcpy(old_display_str, r->display_str);
    strncpy(old_unit_suffix, r->unit_suffix ? r->unit_suffix : "",
            sizeof(old_unit_suffix) - 1);
    old_unit_suffix[sizeof(old_unit_suffix) - 1] = '\0';

    meter_reading_write_begin();
#ifdef METER_DATA_HOST_TESTS
    meter_data_test_call_hook(METER_DATA_TEST_HOOK_PROCESS_AFTER_WRITE_BEGIN);
#endif

    /* Save raw frame for debug display */
    for (int i = 0; i < 12; i++) r->dbg_frame[i] = frame[i];
    r->submode = submode;
    r->continuity_beep = false;
    r->aux_freq_hz = 0.0f;
    r->expected_frame_family =
        (uint8_t)fpga_meter_frame_family_for_submode(submode);
    r->observed_frame_family =
        observed_frame_family(r->expected_frame_family, frame);
    r->reject_reason = METER_REJECT_NONE;
    if (meter_stock_fsm.stock_mode != stock_mode_from_ui_submode(submode)) {
        meter_stock_fsm_reset(stock_mode_from_ui_submode(submode));
    }
    meter_sync_stock_fsm_debug(r);

    /* Extract cross-byte nibble pairs */
    uint8_t b2 = frame[2], b3 = frame[3], b4 = frame[4];
    uint8_t b5 = frame[5], b6 = frame[6];

    uint8_t nib0 = (b2 & 0xF0) | (b3 & 0x0F);
    uint8_t nib1 = (b3 & 0xF0) | (b4 & 0x0F);
    uint8_t nib2 = (b4 & 0xF0) | (b5 & 0x0F);
    uint8_t nib3 = (b5 & 0xF0) | (b6 & 0x0F);

    /* Save pre-lookup nibbles for debug */
    r->dbg_nibbles[0] = nib0;
    r->dbg_nibbles[1] = nib1;
    r->dbg_nibbles[2] = nib2;
    r->dbg_nibbles[3] = nib3;

    uint8_t digit0 = bcd_nibble_lookup(nib0);
    uint8_t digit1 = bcd_nibble_lookup(nib1);
    uint8_t digit2 = bcd_nibble_lookup(nib2);
    uint8_t digit3 = bcd_nibble_lookup(nib3);

    /* Save post-lookup digit codes for debug */
    r->dbg_raw_digits[0] = digit0;
    r->dbg_raw_digits[1] = digit1;
    r->dbg_raw_digits[2] = digit2;
    r->dbg_raw_digits[3] = digit3;
    if (fpga_meter_frame_family_has_stock_marker(
            (uint8_t)FPGA_METER_FRAME_FAMILY_CONTINUITY) &&
        !frame_has_voltage_payload_marker(frame) &&
        raw_digits_are_continuity_marker(r->dbg_raw_digits)) {
        r->observed_frame_family =
            (uint8_t)FPGA_METER_FRAME_FAMILY_CONTINUITY;
    }

    /*
     * THE FRAME IS SEVEN-SEGMENT TEXT (issue #15, EXP-27 on unit #1, EXP-205
     * on unit #2). Two things the segment lookup throws away are meaning:
     *
     *  - bit 4 of a digit's nibble is its DECIMAL POINT, lit on the digit the
     *    point precedes. The SoC draws "9.924", " 0.17", "9.623" with it, and
     *    "2168", "2978" without. Exactly one lit DP is a decimal position;
     *    none means the text is an integer or the submode's own rule applies.
     *    DCV is excluded here: its point rides the stock range classes and the
     *    +10000 extension below, which were measured separately.
     *  - a leading blank glyph is a leading SPACE: " 0.17", "  28". Those
     *    digits are zeros for the value and nothing for the display; they are
     *    not the blank/partial-blank special frames, which are blank all the
     *    way through.
     */
    /* nib0's bit 4 is NOT a point: it is frame[2] bit 4, the minus sign
     * (stock's VNEG at 0x08037166; a point before the first digit would have
     * nothing to separate). Counting it here made every negative reading
     * outside DCV carry two "points" and lose its real one (2026-10-03,
     * @saulvalenzuela23's #37 frames). */
    (void)nib0;
    uint8_t dp_bits = (uint8_t)(((nib1 & 0x10U) ? 2U : 0U) |
                                ((nib2 & 0x10U) ? 4U : 0U) | ((nib3 & 0x10U) ? 8U : 0U));
    uint8_t frame_dp = (dp_bits == 2U) ? 1U : (dp_bits == 4U) ? 2U : (dp_bits == 8U) ? 3U : 0U;
    uint8_t text_codes[4] = { digit0, digit1, digit2, digit3 };
    uint8_t leading_blanks = 0;
    bool text_numeric = false;
    while (leading_blanks < 3U && text_codes[leading_blanks] == 0x10U) {
        leading_blanks++;
    }
    if (leading_blanks > 0) {
        text_numeric = true;
        for (uint8_t k = leading_blanks; k < 4U; k++) {
            if (text_codes[k] > 9U) text_numeric = false;
        }
    }
    if (text_numeric) {
        for (uint8_t k = 0; k < leading_blanks; k++) text_codes[k] = 0;
        digit0 = text_codes[0];
        digit1 = text_codes[1];
        digit2 = text_codes[2];
        digit3 = text_codes[3];
    }

    /* Parse status flags from byte [7]. The stock parser treats this as the
     * status byte for data frames and as an integrity marker for echo frames. */
    uint8_t status = frame[7];
    /* Bit 2 is the x100 range in resistance and continuity, not AC: the
     * 300 kOhm reading of EXP-206 carries frame[7] = 0x24. Gate the AC
     * diagnostic by submode, as frame[7] bit 0 is gated below. */
    r->is_ac = (submode != 6 && submode != 7) && (status & (1 << 2)) != 0;
    r->is_auto_range = (status & (1 << 3)) != 0;
    /* The sign is frame[2] bit 4 in every function: stock negates on it
     * (VNEG at 0x08037166, documented in meter_math_pipeline_annotated.c since
     * 2026-04 but never implemented here). Bench, @saulvalenzuela23 #37:
     * -2.0030 V arrives as frame[2] = 0xB6 with frame[7] = 0x00, so the old
     * rule below alone showed +2.003 V. frame[7] bit 0 is kept for DCV and
     * DC A, where @Stlkv measured it on a -00.03 mA frame (EXP-205 5c), but
     * no longer for DC mA: a stock unit (#101, 2026-11-27) sends frame[7] =
     * 0x01 in every DC mA frame, +5.044 mA with a real current included,
     * which the rule showed as -5.044 mA. There the bit goes with the "m" of
     * the unit and frame[2] bit 4 alone is the sign. */
    r->negative = ((frame[2] & 0x10U) != 0U) ||
                  ((submode == 0 || submode == 3) &&
                   (status & (1 << 0)) != 0);

    /* Parse flags from byte [6] */
    uint8_t flags = frame[6];
    r->is_hold = (flags & (1 << 6)) != 0;
    uint16_t extra = ((uint16_t)frame[10] << 8) | frame[11];

    /* Record distinct frame[6] values for Phase 1 diagnostic.
     * Push-front with dedup: if the current value is already in the
     * history, leave it alone. Otherwise insert at slot 0 and shift
     * older entries down, dropping the oldest. */
    {
        bool seen = false;
        for (int k = 0; k < meter_f6_history_count; k++) {
            if (meter_f6_history[k] == flags) { seen = true; break; }
        }
        if (!seen) {
            int n = meter_f6_history_count;
            if (n < METER_F6_HISTORY_LEN) n++;
            for (int k = n - 1; k > 0; k--) {
                meter_f6_history[k] = meter_f6_history[k - 1];
            }
            meter_f6_history[0] = flags;
            meter_f6_history_count = (uint8_t)n;
        }
    }

    /* Range indicators from frame[6] bits 4-5. */
    r->range_indicator = (flags >> 4) & 0x03;

    /* Legacy probe classification kept for diagnostics and UI state. */
    if (status & (1 << 1)) {
        r->probe_type = 1;
    } else if (status & (1 << 0)) {
        r->probe_type = 2;
    } else if (status & (1 << 3)) {
        r->probe_type = 2;
    } else {
        r->probe_type = 0;
    }

    /* Legacy "range command" field kept for old debug output. Stock DMM
     * firmware renders autonomous FPGA/meter-IC range feedback; it does not
     * use this value as a range-select command. */
    r->range_cmd = r->probe_type;

    /* --- Special value detection --- */

    if (meter_submode_invalid(submode)) {
        r->reject_reason = METER_REJECT_INVALID_SUBMODE;
        METER_REJECT_FRAME();
        return;
    }

    if (frame_has_zero_detect_status(frame) &&
        submode_accepts_zero_detect_short(submode) &&
        !frame_has_voltage_payload_marker(frame) &&
        zero_detect_signature_is_trusted(submode, r->dbg_raw_digits)) {
        finish_zero_detect_short(r, submode, frame);
        METER_FINISH_FRAME();
        return;
    }

    if (voltage_frame_missing_required_marker(r, frame) ||
        dcv_frame_has_unresolved_status20(r, frame) ||
        frame_is_voltage_payload(submode, frame) ||
        frame_family_mismatch(r)) {
        r->reject_reason = METER_REJECT_WRONG_FRAME_FAMILY;
        METER_REJECT_FRAME();
        return;
    }

    if (submode_requires_ac_evidence(submode) && !meter_fn_confirmed &&
        !frame_has_ac_evidence(submode, status, extra)) {
        r->reject_reason = METER_REJECT_MISSING_AC_EVIDENCE;
        METER_REJECT_FRAME();
        return;
    }

    /* Overload: "OL", and the SoC's other spelling " 0L " (blank, 0, L,
     * blank) -- what resistance shows on open probes, continuity above its
     * threshold and diode above its range (units #1 and #2). */
    if ((digit0 == 0x0A && digit1 == 0x0B) ||
        (digit0 == 0x10 && digit1 == 0x00 && digit2 == 0x0E && digit3 == 0x10)) {
        meter_clear_payload(r);
        r->result_class = METER_RESULT_OVERLOAD;
        strcpy(r->display_str, "OL");
        r->bar_fraction = 1.0f;
        METER_FINISH_FRAME();
        return;
    }

    /* Blank display */
    if (digit0 == 0x10 && digit1 == 0x10) {
        meter_clear_payload(r);
        r->result_class = METER_RESULT_BLANK;
        strcpy(r->display_str, "---");
        METER_FINISH_FRAME();
        return;
    }

    /* Partial blank */
    if (digit0 == 0x10 && digit1 == 0x11) {
        meter_clear_payload(r);
        r->result_class = METER_RESULT_BLANK;
        strcpy(r->display_str, "---");
        METER_FINISH_FRAME();
        return;
    }

    /* Continuity detection */
    if (digit1 == 0x12 && digit2 == 0x0A && digit3 == 5) {
        meter_clear_payload(r);
        r->result_class = METER_RESULT_CONTINUITY;
        r->continuity_beep = true;
        r->unit_suffix = "Ohm";
        /* Still try to show a value if digit0 is valid */
        if (digit0 <= 9) {
            r->digits[0] = digit0;
            r->digits[1] = 0;
            r->digits[2] = 0;
            r->digits[3] = 0;
            r->bcd_value = digit0;
            r->decimal_pos = 0;
            format_reading(r, submode);
        } else {
            strcpy(r->display_str, "CONT");
            r->value = 0.0f;
        }
        METER_FINISH_FRAME();
        return;
    }

    /* Invalid digits */
    if (digit0 == 0xFF || digit1 == 0xFF || digit2 == 0xFF || digit3 == 0xFF) {
        meter_clear_payload(r);
        r->result_class = METER_RESULT_INVALID;
        strcpy(r->display_str, "ERR");
        METER_FINISH_FRAME();
        return;
    }

    if (!raw_digits_are_all_bcd(text_codes)) {
        /*
         * The segment lookup returns real digit values only for 0..9. Other
         * stock-visible codes represent OL glyphs, blanks, continuity icons,
         * mode-change/special states, or unmapped patterns. The terminal cases
         * above handle the known complete glyph families; any remaining mixed
         * special/digit frame is not a numeric payload. Do not clamp those
         * codes into decimal digits, because that turns transient meter-ASIC
         * state into confident-looking voltages such as the low-DCV live
         * failures the user is seeing.
         */
        meter_clear_payload(r);
        r->result_class = METER_RESULT_INVALID;
        strcpy(r->display_str, "ERR");
        METER_FINISH_FRAME();
        return;
    }

    /* --- Normal BCD value --- */

    uint8_t d0 = digit0;
    uint8_t d1 = digit1;
    uint8_t d2 = digit2;
    uint8_t d3 = digit3;

    if (submode != 0 && submode != 1 &&
        submode != 6 && submode != 7 && (frame[2] & 0x08U) != 0U) {
        /*
         * frame[2].3 is the leading "1" of the 5-digit display (+10000 raw).
         * Proven in DCV (stock formatter) and, since 2026-10-03, in resistance
         * (@saulvalenzuela23 #37: 100.65 Ohm = 0xEC with digits "00.65"),
         * where format_5digit() below shows it, and (2026-11-11, unit #2)
         * in ACV: 1.6320 V on a 60 Hz 0-3.3 V square (2 V range), and
         * mains "20.97" + leading 1 = 120.97 V (Fluke 121.3 V).
         * Elsewhere it stays refused:
         * a 4-digit display with a silent +10000 is the mismatch this guards.
         */
        r->reject_reason = METER_REJECT_UNSUPPORTED_EXTENSION;
        METER_REJECT_FRAME();
        return;
    }

    r->digits[0] = d0;
    r->digits[1] = d1;
    r->digits[2] = d2;
    r->digits[3] = d3;
    r->bcd_value = d0 * 1000 + d1 * 100 + d2 * 10 + d3;
    if (frame[2] & 0x08U) {
        r->bcd_value += 10000;
    }

    uint8_t raw_digit_codes[4] = { digit0, digit1, digit2, digit3 };

    meter_stock_fsm_apply(submode, frame, raw_digit_codes);
    r->decimal_pos = decimal_pos_from_stock(submode, &meter_stock_fsm);
    if (submode != 0) {
        if (frame_dp) {
            r->decimal_pos = frame_dp;          /* the SoC's own point */
        } else if (text_numeric || submode == 6 || submode == 7) {
            r->decimal_pos = 0;                 /* "  28", "2168": no point, an integer */
        }
    }
    r->unit_variant = meter_stock_fsm.variant;
    r->unit_suffix = unit_suffix_from_stock(submode, meter_stock_fsm.unit_index);
    (void)apply_stock_dcv_voltage_range_hint(r, submode, frame);

    if (((submode == 0 && frame[8] == 0x02 && frame[9] == 0x00) ||
         submode_requires_ac_evidence(submode)) &&
        frame_extra_is_empirical_line_frequency_hint(extra)) {
        r->aux_freq_hz = (float)extra;
    } else if (submode == 1 && meter_fn_confirmed && extra != 0U) {
        /* rx[10..11] is the SoC's frequency in Hz in ACV (60 Hz -> 0x003C,
         * 1 kHz -> 0x03E9 on unit #2), as stock prints it in Auto. */
        r->aux_freq_hz = (float)extra;
    }

    /* Format the display string and compute float value */
    r->result_class = METER_RESULT_NORMAL;
    r->continuity_beep = false;
    format_reading(r, submode);
    if (!apply_stock_dcv_decimal_exponent(r, submode, frame) &&
        submode == 1 && r->bcd_value >= 10000 &&
        r->decimal_pos >= 1 && r->decimal_pos <= 3) {
        /* ACV above the 2 V range: the leading 1 goes in front of the
         * frame's own point ("20.97" + 1 -> 120.97 V on mains, unit #2). */
        format_5digit(r, (uint8_t)(4u - r->decimal_pos));
    }
    if (submode != 0 && r->decimal_pos == 0) {
        /* format_reading()'s divisor treats position 0 as four decimals and
         * leaves DCV to the class path above; outside DCV, no point means the
         * text is the integer it shows. */
        r->value = (float)r->bcd_value;
        if (r->negative) r->value = -r->value;
    }

    /*
     * Resistance and continuity: the SoC's text and its range bits, no
     * per-unit coefficient (the 0.0304 low-ohm factor is withdrawn -- shorted
     * probes read as " 0.17" on unit #2 and " 0.14" on unit #1, which is lead
     * resistance, not 0.5 Ohm). Measured on both units, EXP-27 / EXP-205:
     *
     *   frame[7] & 0x04           upper band, no point in the digits. With
     *                             frame[8] bit 7 they are hundreds of ohms
     *                             ("2978" -> 297.8 kOhm); without it they are
     *                             kilohms, which stock writes as megaohms
     *                             with three decimals ("3006" -> 3.006 MOhm)
     *   a point in the frame      the text as shown; frame[6] upper nibble 4
     *                             is the kOhm regime ("9.924" -> 9.924 kOhm),
     *                             otherwise ohms (" 0.17" -> 0.17 Ohm)
     *   no point                  integer ohms; in the kOhm regime shown with
     *                             three decimals ("2168" -> 2.168 kOhm)
     *
     * The continuity submode reads the same text (" 0.17" on shorted probes,
     * " 0L " above the SoC's threshold); whether a number there should also
     * beep is display policy and is left as it was.
     */
    if (submode == 6 || submode == 7) {
        char *s = r->display_str;
        bool kohm_regime = (flags & 0xF0U) == 0x40U;

        if ((status & 0x04U) && !(frame[8] & 0x80U)) {
            /* The megaohm range above 2 MOhm. Measured 2026-12-03 on a stock
             * unit with 1 MOhm resistors in series, in Resistance and in
             * Automatic: three sent 3006 (stock 3.006 MOhm, a Brymen BM869s
             * 3.0064 MOhm) and five sent 5004 (stock 5.004, the Brymen
             * 5.0290). Read as hundreds of ohms they came out a tenth:
             * 300.6 and 500.4 kOhm. */
            format_5digit(r, 3);
            r->unit_suffix = "MOhm";
        } else if (status & 0x04U) {
            float kohm = (float)r->bcd_value * 0.1f;
            r->value = kohm;
            r->unit_suffix = "kOhm";
            r->decimal_pos = 0;
            format_4digit_unsigned(kohm, s);
        } else if (r->bcd_value >= 10000 || (!frame_dp && (frame[8] & 0x80U))) {
            /* The 5-digit display, read the way the SoC formats it:
             *   - an explicit point in the digits wins;
             *   - otherwise frame[8] bit 7 = the 2 kOhm range, four decimals
             *     ("x.xxxx" kOhm);
             *   - frame[2] bit 3 = the leading digit is 1.
             * Settled 2026-10-05 on unit #1 against two reference meters:
             * 220 Ohm sent 2203 + bit 7 (DMM 218.2 -> 0.2203 kOhm), 1 kOhm sent
             * leading 1 + 0103 + bit 7 (DMM 1.005 k -> 1.0103 kOhm), and 2.2 k /
             * 10 k sent explicit points with bit 7 clear. The 220 Ohm frame was
             * PREDICTED before it was measured, from unit #2's "2.2 kOhm" fixture
             * (2168 + bit 7), which was therefore a 220 Ohm part (216.8 Ohm).
             * @saulvalenzuela23's 1 kOhm (9977 + bit 7 -> his meter showed
             * 0.9977 kOhm) fits too. Before this, both cases read 10x high. */
            uint8_t decimals = frame_dp ? (uint8_t)(4U - frame_dp)
                             : (frame[8] & 0x80U) ? 4U : 0U;
            format_5digit(r, decimals);
            r->unit_suffix = kohm_regime ? "kOhm" : "Ohm";
        } else if (frame_dp) {
            r->unit_suffix = kohm_regime ? "kOhm" : "Ohm";
        } else if (kohm_regime) {
            float kohm = (float)r->bcd_value * METER_KOHM_UNIT_FACTOR;
            r->value = kohm;
            r->unit_suffix = "kOhm";
            format_4digit_unsigned(kohm, s);
        } else {
            r->unit_suffix = "Ohm";
        }
        {
            float abs_v = r->value < 0.0f ? -r->value : r->value;
            float full_scale = (submode < 11) ? bar_full_scale[submode] : 1000.0f;
            r->bar_fraction = abs_v / full_scale;
            if (r->bar_fraction > 1.0f) r->bar_fraction = 1.0f;
        }
    }

    /*
     * DC A, lowest range: frame[8] bit 7 with no point in the digits is four
     * decimals, the reading resistance and DCV already give that bit. A retail
     * unit on stock V1.2.0 (#101) sent digits "0007" with frame[8] = 0x81
     * while stock's own state held -0.0007 (0x20001028), 4 in its decimals
     * byte (0x2000102C) and the unit code A; the X.XXX fallback made that
     * -0.007 A. Those frames, all taken with nothing on the 10 A socket, are
     * the evidence, so this is DC A with exactly these bits and nothing wider.
     */
    if (submode == 3 && !frame_dp && (frame[8] & 0x80U)) {
        format_5digit(r, 4);
        float abs_a = r->value < 0.0f ? -r->value : r->value;
        r->bar_fraction = abs_a / bar_full_scale[submode];
        if (r->bar_fraction > 1.0f) r->bar_fraction = 1.0f;
    }

    /*
     * Capacitance: the frame describes itself (unit #2, EXP-205 and five
     * capacitors on 2026-09-07). frame[7] == 0x10 marks the function; the
     * unit is frame[6]'s upper nibble, 0x2_ nF and 0x1_ uF; the point is in
     * the digits ("9.623" nF, "9.697" uF, "100.6" nF, "90.36" uF). The mF
     * range was never on the bench, so any other nibble is refused rather
     * than guessed. Synthetic frames without the 0x10 marker keep the stock
     * formatter's default, which is what the older tests describe.
     */
    if (submode == 9 && status == 0x10U) {
        uint8_t cap_unit = (uint8_t)(flags & 0xF0U);
        if (cap_unit == 0x20U) {
            r->unit_suffix = "nF";
        } else if (cap_unit == 0x10U) {
            r->unit_suffix = "uF";
        } else {
            r->reject_reason = METER_REJECT_UNSUPPORTED_EXTENSION;
            METER_REJECT_FRAME();
            return;
        }
    }

    METER_FINISH_FRAME();
}

bool meter_data_valid(void)
{
    return meter_reading.valid;
}

float meter_data_get_value(void)
{
    return meter_reading.value;
}

const char *meter_data_get_display_str(void)
{
    return meter_reading.display_str;
}

float meter_data_get_bar_fraction(void)
{
    return meter_reading.bar_fraction;
}

bool meter_continuity_is_short(const meter_reading_t *r, float threshold_ohm)
{
    if (!r->valid) return false;
    if (r->continuity_beep || r->result_class == METER_RESULT_CONTINUITY)
        return true;
    if (r->result_class != METER_RESULT_NORMAL) return false;
    if (!r->unit_suffix || strcmp(r->unit_suffix, "Ohm") != 0) return false;
    return r->value >= 0.0f && r->value < threshold_ohm;
}
