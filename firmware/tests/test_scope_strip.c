/*
 * Host test for the scope measurement strip (scope_strip.c; softkey UI P2,
 * slice 2). The strip is fixed geometry -- four 77 px cells per row -- so
 * the failure that matters is a number that does not fit, which the firmware
 * would cut at the last whole glyph: "Vpp 1.9" for "Vpp 1.99V". This walks
 * every preset over the extremes each quantity can reach and checks:
 *
 *   1. every cell has a label and a value, and fits its cell;
 *   2. "--" (dim) exactly when there is nothing to report;
 *   3. +Pk + -Pk == Vpp in counts, for every record (Levels preset);
 *   4. the formatters' rounding edges ("1.00V", not "1000mV");
 *   5. a clipped record never shows an amplitude, only "clip";
 *   5b. Freq shows "fs low" exactly when the estimator refused for too few
 *       samples per period (#120);
 *   6. negative control: a value too wide for a cell IS reported as not fitting.
 *
 * Build: make test-scope-strip
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "scope_strip.h"
#include "font.h"

void lcd_set_pixel(uint16_t x, uint16_t y, uint16_t c) { (void)x; (void)y; (void)c; }
void lcd_set_window(uint16_t x, uint16_t y, uint16_t w, uint16_t h) { (void)x; (void)y; (void)w; (void)h; }
void lcd_write_data(uint16_t d) { (void)d; }
void lcd_blit_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t *p) { (void)x; (void)y; (void)w; (void)h; (void)p; }
void lcd_fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t c) { (void)x; (void)y; (void)w; (void)h; (void)c; }

static unsigned checks, fails;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; if (fails <= 25) { printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } } while (0)

static void expect(const char *got, const char *want, const char *what)
{
    CHECK(strcmp(got, want) == 0, "%s: got \"%s\", want \"%s\"", what, got, want);
}

int main(void)
{
    char b[SCOPE_STRIP_TXT];

    /* 4. formatter edges */
    scope_fmt_volts(b, sizeof b, 0.9994f);  expect(b, "999mV", "volts 0.9994");
    scope_fmt_volts(b, sizeof b, 0.9995f);  expect(b, "1.00V", "volts 0.9995");
    scope_fmt_volts(b, sizeof b, 9.996f);   expect(b, "10.0V", "volts 9.996");
    scope_fmt_volts(b, sizeof b, 99.96f);   expect(b, "100V",  "volts 99.96");
    scope_fmt_volts(b, sizeof b, -1.0f);    expect(b, "0mV",   "volts negative");
    /* Signed volts and the trigger level (#146): code 156 is 0 V. */
    scope_fmt_volts_signed(b, sizeof b, -0.25f);   expect(b, "-250mV", "signed -0.25");
    scope_fmt_volts_signed(b, sizeof b, 1.2f);     expect(b, "1.20V",  "signed 1.2");
    scope_fmt_volts_signed(b, sizeof b, -0.0004f); expect(b, "0mV",    "signed rounds to zero");
    scope_fmt_trig_level(b, sizeof b, NULL, 156 * 16, 156 * 16, 0.04f);       expect(b, "0mV",   "level 0 is 0 V");
    scope_fmt_trig_level(b, sizeof b, NULL, 181 * 16, 156 * 16, 0.04f);       expect(b, "1.00V", "level +25 codes");
    scope_fmt_trig_level(b, sizeof b, NULL, 131 * 16, 156 * 16, 0.04f);       expect(b, "-1.00V", "level -25 codes");
    scope_fmt_trig_level(b, sizeof b, NULL, 156 * 16 + 8, 156 * 16, 0.04f);   expect(b, "20mV",  "level half a code");
    {   char pb[24];    /* input_handler.c's popup buffer; the widest one fits */
        scope_fmt_trig_level(pb, sizeof pb, "Trig level ", 166 * 16, 156 * 16, 0.4f);   expect(pb, "Trig level 4.00V", "popup volts");
        scope_fmt_trig_level(pb, sizeof pb, "Level 50%: ", 28 * 16, 156 * 16, 2.0f);    expect(pb, "Level 50%: -256V", "widest popup");
        scope_fmt_trig_level(pb, sizeof pb, "Trig level ", 200 * 16, 156 * 16, 0.0f);   expect(pb, "Trig level 200", "no gain popup");
    }
    /* A moved 0 V (vertical position): the level counts from it. */
    scope_fmt_trig_level(b, sizeof b, NULL, 181 * 16, 181 * 16, 0.04f);       expect(b, "0mV",   "level at a moved 0 V");
    scope_fmt_trig_level(b, sizeof b, NULL, 156 * 16, 181 * 16, 0.04f);       expect(b, "-1.00V", "code 156 under a moved 0 V");
    /* No gain: the code, as before, never a made-up voltage. */
    scope_fmt_trig_level(b, sizeof b, NULL, 156 * 16, 156 * 16, 0.0f);        expect(b, "code 156", "no gain softkey");
    scope_fmt_trig_level(b, sizeof b, NULL, 156 * 16 + 8, 156 * 16, 0.0f);    expect(b, "156.50",   "no gain fraction");
    scope_fmt_hz(b, sizeof b, 999.96f);     expect(b, "1.00kHz", "hz 999.96");
    /* Seconds: the bench showed "Per 1000us" for a 1 kHz sine (2026-12-16). */
    scope_fmt_seconds(b, sizeof b, 999.9e-6f); expect(b, "1.00ms", "s 999.9us");
    scope_fmt_seconds(b, sizeof b, 999.4e-6f); expect(b, "999us",  "s 999.4us");
    scope_fmt_seconds(b, sizeof b, 9.996e-3f); expect(b, "10.0ms", "s 9.996ms");
    scope_fmt_seconds(b, sizeof b, 99.96e-3f); expect(b, "100ms",  "s 99.96ms");
    scope_fmt_seconds(b, sizeof b, 0.9996f);   expect(b, "1.00s",  "s 0.9996");
    scope_fmt_seconds(b, sizeof b, 9.996e-6f); expect(b, "10.0us", "s 9.996us");
    scope_fmt_seconds(b, sizeof b, 0.9996e-6f); expect(b, "1.00us", "s 999.6ns");
    /* And everywhere: no unit ever shows a mantissa of 1000 or more. */
    for (double e = -9.0; e < 2.0; e += 0.0001) {
        float s = (float)pow(10.0, e);
        scope_fmt_seconds(b, sizeof b, s);
        CHECK(atoi(b) < 1000, "seconds %g formats as '%s'", (double)s, b);
        if (e < 0.0) {                      /* 1 Hz .. 100 MHz */
            scope_fmt_hz(b, sizeof b, s * 1e8f);
            CHECK(atoi(b) < 1000, "hz %g formats as '%s'", (double)(s * 1e8f), b);
        }
        scope_fmt_volts(b, sizeof b, s);    /* 1 nV .. 100 V */
        CHECK(atoi(b) < 1000, "volts %g formats as '%s'", (double)s, b);
    }
    scope_fmt_hz(b, sizeof b, 9999.6f);     expect(b, "10.0kHz", "hz 9999.6");
    scope_fmt_hz(b, sizeof b, 1000000.0f);  expect(b, "1.00MHz", "hz 1M");
    scope_fmt_hz(b, sizeof b, 9996.0f);     expect(b, "10.0kHz", "hz 9996");
    scope_fmt_hz(b, sizeof b, 99960.0f);    expect(b, "100kHz",  "hz 99960");
    scope_fmt_hz(b, sizeof b, 999600.0f);   expect(b, "1.00MHz", "hz 999600");
    scope_fmt_seconds(b, sizeof b, 0.001f); expect(b, "1.00ms", "s 1ms");
    scope_fmt_seconds(b, sizeof b, 0.0999f);expect(b, "99.9ms", "s 99.9ms");
    scope_fmt_seconds(b, sizeof b, 0.5f);   expect(b, "500ms", "s 0.5");

    /* 1-3, 5: every preset over the extremes */
    static const float ks[]  = { 0.0f, 0.00005f, 0.0218f, 0.279f, 2.79f, 5.0f };
    static const float hzs[] = { 0.0f, 0.05f, 1.0f, 999.94f, 999.96f, 9994.9f, 9999.4f, 12345.0f,
                                 99949.0f, 99999.0f, 999449.0f, 999951.0f, 1.25e6f, 62.5e6f, 999e6f };
    static const float fss[] = { 0.0f, 1000.0f, 12490.0f, 49930.1f, 119678.0f, 125e6f };
    static const float smps[]= { 0.2f, 0.99f, 1.0f, 37.4f, 1023.0f };
    static const uint8_t pps[][2] = { {128,128}, {0,255}, {1,254}, {120,135}, {10,250} };
    unsigned cells = 0;

    for (uint8_t p = 0; p < SCOPE_STRIP_PRESET_COUNT; p++)
    for (unsigned ki = 0; ki < sizeof ks / sizeof ks[0]; ki++)
    for (unsigned hi = 0; hi < sizeof hzs / sizeof hzs[0]; hi++)
    for (unsigned fi = 0; fi < sizeof fss / sizeof fss[0]; fi++)
    for (unsigned si = 0; si < sizeof smps / sizeof smps[0]; si++)
    for (unsigned pi = 0; pi < sizeof pps / sizeof pps[0]; pi++)
    for (int have = 0; have < 2; have++)
    for (int clip = 0; clip < 2; clip++)
    for (int fsl = 0; fsl < 2; fsl++) {
        scope_strip_input_t in;
        memset(&in, 0, sizeof in);
        in.enabled = true;
        in.have = have;
        in.fs_low = fsl;
        in.k = ks[ki]; in.hz = hzs[hi]; in.fs = fss[fi];
        uint8_t lo = pps[pi][0], hiv = pps[pi][1];
        in.m.valid = have;
        in.m.lo_robust = lo; in.m.hi_robust = hiv;
        in.m.pp_robust = (uint8_t)(hiv - lo);
        in.m.min = lo; in.m.max = hiv; in.m.pp = in.m.pp_robust;
        in.m.mean = lo + 0.37f * (float)(hiv - lo);
        in.m.ac_rms = 0.5f * (float)(hiv - lo);
        in.m.clipped = clip;
        in.m.level_valid = (hiv - lo) >= 8;
        in.m.duty_pct = (si == 0) ? 0.0f : (si == 4) ? 100.0f : 49.96f;
        in.m.period_valid = in.m.level_valid;
        in.m.period_samples = smps[si];
        in.m.rise_valid = in.m.fall_valid = in.m.level_valid;
        in.m.rise_samples = in.m.fall_samples = smps[si];

        scope_strip_cell_t c[SCOPE_STRIP_CELLS];
        /* A peak-detect record: same labels, and nothing but Vpp has a value. */
        {
            scope_strip_cell_t q[SCOPE_STRIP_CELLS];
            scope_strip_cells(p, &in, c);
            in.peak = true;
            in.m.pp = (uint8_t)(in.m.pp_robust + 1u);       /* distinguishable */
            scope_strip_cells(p, &in, q);
            for (int i = 0; i < SCOPE_STRIP_CELLS; i++) {
                bool vpp = !strcmp(q[i].label, "Vpp");
                CHECK(!strcmp(q[i].label, c[i].label), "peak: preset %u cell %d label changed", p, i);
                CHECK(scope_strip_cell_fits(&q[i]), "peak: \"%s %s\" does not fit", q[i].label, q[i].value);
                CHECK((vpp && have) != !strcmp(q[i].value, "--"), "peak: %s reads \"%s\"", q[i].label, q[i].value);
                if (vpp && have && !clip && in.k <= 0.0f)
                    CHECK(atoi(q[i].value) == in.m.pp, "peak: Vpp is not max - min");
            }
            in.peak = false;
            in.m.pp = in.m.pp_robust;
        }
        scope_strip_cells(p, &in, c);
        for (int i = 0; i < SCOPE_STRIP_CELLS; i++, cells++) {
            CHECK(c[i].label && c[i].label[0], "preset %u cell %d: no label", p, i);
            CHECK(c[i].value[0], "preset %u cell %d (%s): empty value", p, i, c[i].label);
            CHECK(scope_strip_cell_fits(&c[i]), "preset %s cell %d: \"%s %s\" does not fit %d px",
                  scope_strip_preset_name(p), i, c[i].label, c[i].value, SCOPE_STRIP_CELL_W);
            /* A translated Duty label may take 37 px (#160). The paddings are
             * scope_strip.c's: 1 + label + 3 + value + 3. */
            if (!strcmp(c[i].label, "Duty"))
                CHECK(1 + 37 + 3 + font_string_width(c[i].value, &font_small) + 3 <= SCOPE_STRIP_CELL_W,
                      "Duty \"%s\" leaves no room for a 37 px label", c[i].value);
            const bool dash = strcmp(c[i].value, "--") == 0;
            CHECK(dash == (c[i].tone == SCOPE_STRIP_TONE_NA), "preset %u cell %d: \"--\" and the dim tone disagree", p, i);
            if (!have) CHECK(dash, "preset %u cell %d: a value with no record (\"%s\")", p, i, c[i].value);
            const bool amp = !strcmp(c[i].label, "Vpp") || !strcmp(c[i].label, "Vrms") ||
                             !strcmp(c[i].label, "+Pk") || !strcmp(c[i].label, "-Pk");
            if (amp && have && clip)
                CHECK(!strcmp(c[i].value, "clip") && c[i].tone == SCOPE_STRIP_TONE_CLIP,
                      "clipped record shows an amplitude: %s %s", c[i].label, c[i].value);
            if (!amp && have && clip && strcmp(c[i].value, "--") && strcmp(c[i].value, "fs low"))
                CHECK(c[i].tone == SCOPE_STRIP_TONE_VALUE, "timing cell marked clip");
            /* #120: Freq says "fs low", in the warning tone, exactly when the
             * estimator refused for too few samples per period. */
            if ((!strcmp(c[i].label, "Duty") || !strcmp(c[i].label, "Per")) &&
                have && fsl && in.hz <= 0.0f)
                CHECK(!strcmp(c[i].value, "--"),
                      "%s \"%s\" under fs low: the record is a fold", c[i].label, c[i].value);
            if (!strcmp(c[i].label, "Freq")) {
                const bool want = have && fsl && in.hz <= 0.0f;
                CHECK(want == !strcmp(c[i].value, "fs low") &&
                      want == (c[i].tone == SCOPE_STRIP_TONE_FS_LOW),
                      "Freq cell \"%s\" (have %d fs_low %d hz %g)", c[i].value, have, fsl,
                      (double)in.hz);
            }
        }
        /* 3. +Pk + -Pk == Vpp, in counts (k == 0 prints counts exactly) */
        if (p == SCOPE_STRIP_LEVELS && have && !clip) {
            const float up = (float)in.m.hi_robust - in.m.mean, dn = in.m.mean - (float)in.m.lo_robust;
            CHECK(up >= 0.0f && dn >= 0.0f, "negative peak");
            CHECK((up + dn) == (float)in.m.pp_robust, "+Pk + -Pk != Vpp (%g + %g vs %u)", up, dn, in.m.pp_robust);
        }
    }

    /* Basic is Freq Vpp Vrms Duty; Levels has no absolute level (F44). */
    {
        scope_strip_input_t in; memset(&in, 0, sizeof in);
        scope_strip_cell_t c[SCOPE_STRIP_CELLS];
        scope_strip_cells(SCOPE_STRIP_BASIC, &in, c);
        expect(c[0].label, "Freq", "basic 0"); expect(c[1].label, "Vpp", "basic 1");
        expect(c[2].label, "Vrms", "basic 2"); expect(c[3].label, "Duty", "basic 3");
        scope_strip_cells(SCOPE_STRIP_LEVELS, &in, c);
        for (int i = 0; i < 4; i++)
            CHECK(strcmp(c[i].label, "Max") && strcmp(c[i].label, "Min") && strcmp(c[i].label, "Mean"),
                  "Levels shows an absolute level (%s) with gain-only cal", c[i].label);
    }

    /* Preset cycling wraps and names every preset. */
    scope_strip_preset_set(0);
    for (unsigned i = 0; i < SCOPE_STRIP_PRESET_COUNT; i++) {
        CHECK(strcmp(scope_strip_preset_name(scope_strip_preset_get()), "?"), "unnamed preset %u", i);
        scope_strip_preset_cycle();
    }
    CHECK(scope_strip_preset_get() == 0, "preset cycle does not wrap");

    /* 6. negative control: the fit check can fail */
    {
        scope_strip_cell_t wide = { "Vrms", "1234567.89V", SCOPE_STRIP_TONE_VALUE };
        CHECK(!scope_strip_cell_fits(&wide), "negative control: an oversize cell passed");
    }

    printf("test_scope_strip: %u checks over %u cells, %u failures\n", checks, cells, fails);
    return fails ? 1 : 0;
}
