/*
 * Test: Font system - struct integrity and string width calculation
 */

#include <stdio.h>
#include <string.h>

/* Stub out LCD functions since we're testing font logic only */
#define LCD_WIDTH  320
#define LCD_HEIGHT 240
/* The stubs count what reaches the panel so a test can tell "drew the whole
 * string" from "returned a plausible width". Opaque draws go through
 * lcd_blit_rect (+ lcd_fill_rect for the gap); transparent ones through
 * lcd_set_pixel. */
static unsigned long px_writes = 0;
static unsigned short px_max_x = 0;
static unsigned short win_x = 0, win_w = 0;
/* Columns an opaque draw owns: the glyph window plus any lcd_fill_rect().
 * Fills are not counted in px_writes, so the pixel-count comparisons below
 * keep measuring glyph pixels only. */
static unsigned char col_owned[LCD_WIDTH];
static void cols_mark(unsigned short x, unsigned short w) { for (unsigned i = x; i < (unsigned)x + w && i < LCD_WIDTH; i++) col_owned[i] = 1; }
static void cols_reset(void) { memset(col_owned, 0, sizeof(col_owned)); }
/* Where transparent draws land, for test_string_column(). */
static unsigned char cap_on;
static unsigned char cap[LCD_HEIGHT][LCD_WIDTH];
/* The colour of every pixel, for test_opaque_pixels(). */
static unsigned short fb[LCD_HEIGHT][LCD_WIDTH];
static unsigned long blits = 0;
static void fb_put(unsigned x, unsigned y, unsigned short c) { if (x < LCD_WIDTH && y < LCD_HEIGHT) fb[y][x] = c; }
void lcd_set_pixel(unsigned short x, unsigned short y, unsigned short c) { px_writes++; if (x > px_max_x) px_max_x = x; if (cap_on && x < LCD_WIDTH && y < LCD_HEIGHT) cap[y][x] = 1; fb_put(x, y, c); }
void lcd_set_window(unsigned short x, unsigned short y, unsigned short w, unsigned short h) { (void)y; (void)h; win_x = x; win_w = w; cols_mark(x, w); if (w && x + w - 1 > px_max_x) px_max_x = x + w - 1; }
void lcd_write_data(unsigned short d) { (void)d; px_writes++; }
/* Opaque glyphs arrive as blits of a band of rows (font.c, 2026-12-16). */
void lcd_blit_rect(unsigned short x, unsigned short y, unsigned short w, unsigned short h, const unsigned short *p)
{
    lcd_set_window(x, y, w, h);
    blits++;
    px_writes += (unsigned long)w * h;
    for (unsigned r = 0; r < h; r++)
        for (unsigned c = 0; c < w; c++) fb_put(x + c, y + r, p[r * w + c]);
}
static void px_reset(void) { px_writes = 0; px_max_x = 0; win_x = win_w = 0; }
void lcd_fill_rect(unsigned short x, unsigned short y, unsigned short w, unsigned short h, unsigned short c)
{
    cols_mark(x, w);
    for (unsigned r = 0; r < h; r++)
        for (unsigned i = 0; i < w; i++) fb_put(x + i, y + r, c);
}

#include "font.h"

static int tests_run = 0;
static int tests_passed = 0;

#define TEST(name) do { tests_run++; printf("  %-40s ", name); } while(0)
#define PASS() do { tests_passed++; printf("PASS\n"); } while(0)
#define FAIL(msg) printf("FAIL: %s\n", msg)
#define ASSERT(cond, msg) do { if (cond) { PASS(); } else { FAIL(msg); } } while(0)

static void test_font_struct(const font_t *f, const char *name, int expected_height)
{
    char buf[80];

    snprintf(buf, sizeof(buf), "%s: height = %d", name, expected_height);
    TEST(buf);
    ASSERT(f->height == expected_height, "wrong height");

    snprintf(buf, sizeof(buf), "%s: has glyph data", name);
    TEST(buf);
    ASSERT(f->data != NULL, "null data pointer");

    snprintf(buf, sizeof(buf), "%s: has charmap", name);
    TEST(buf);
    ASSERT(f->charmap != NULL, "null charmap");

    snprintf(buf, sizeof(buf), "%s: num_glyphs > 0", name);
    TEST(buf);
    ASSERT(f->num_glyphs > 0, "no glyphs");

    snprintf(buf, sizeof(buf), "%s: first_char <= last_char", name);
    TEST(buf);
    ASSERT(f->first_char <= f->last_char, "char range inverted");
}

static void test_string_width(void)
{
    TEST("font_small: string width > 0");
    uint16_t w = font_string_width("Hello", &font_small);
    ASSERT(w > 0, "zero width");

    TEST("font_small: empty string width = 0");
    w = font_string_width("", &font_small);
    ASSERT(w == 0, "non-zero width for empty string");

    TEST("font_xlarge: digit width > 0");
    w = font_string_width("13.82", &font_xlarge);
    ASSERT(w > 0, "zero width for digits");

    TEST("font_xlarge: wider string = more pixels");
    uint16_t w1 = font_string_width("1", &font_xlarge);
    uint16_t w5 = font_string_width("12345", &font_xlarge);
    ASSERT(w5 > w1, "5 digits not wider than 1");

    TEST("font_large: 'W' wider than 'i'");
    uint16_t wW = font_string_width("W", &font_large);
    uint16_t wi = font_string_width("i", &font_large);
    ASSERT(wW > wi, "W not wider than i (variable width broken?)");
}

static void test_draw_returns_width(void)
{
    TEST("font_draw_string returns width");
    uint16_t w = font_draw_string(0, 0, "Test", 0xFFFF, 0x0000, &font_medium);
    ASSERT(w > 0, "returned zero");

    TEST("font_draw_char returns advance");
    uint8_t adv = font_draw_char(0, 0, 'A', 0xFFFF, 0x0000, &font_medium);
    ASSERT(adv > 0, "returned zero advance");
}

/* Right-aligned labels at the screen edge must keep their last glyph.
 *
 * Bench, 2026-09-22: the FFT axis label right-aligned to x = 318 read
 * `24.9kH` — font_draw_string() stopped when x + font height passed the
 * edge, pricing a 5 px 'z' at 12 px. The reference is the same string drawn
 * well inside the screen: the pixel count must match, and the rightmost
 * pixel must land inside the panel. The negative control reproduces the old
 * rule on the same glyph advances and shows it would have dropped the 'z'. */
static void test_right_aligned_edge_label(void)
{
    const char *lbl = "24.9kHz";

    px_reset();
    font_draw_string(100, 0, lbl, 0xFFFF, 0x0000, &font_small);
    unsigned long inside = px_writes;

    px_reset();
    font_draw_string_right(LCD_WIDTH - 2, 0, lbl, 0xFFFF, 0x0000, &font_small);
    unsigned long at_edge = px_writes;
    unsigned short max_x = px_max_x;

    TEST("right-aligned label at x=318 draws every glyph");
    ASSERT(at_edge == inside && inside > 0, "pixel count differs from the same string drawn mid-screen");

    TEST("right-aligned label stays inside the panel");
    ASSERT(max_x <= LCD_WIDTH - 2, "rightmost pixel past x_right");

    /* Negative control: the old rule on the same metrics. */
    uint16_t w = font_string_width(lbl, &font_small);
    uint16_t x = (uint16_t)(LCD_WIDTH - 2 - w);
    int dropped = 0;
    for (const char *c = lbl; *c; c++) {
        if (x + font_small.height > LCD_WIDTH) { dropped++; }
        x += font_small.advances[font_small.charmap[*c - font_small.first_char]];
    }
    TEST("negative control: old height-based rule drops the 'z'");
    ASSERT(dropped >= 1, "old rule would not have reproduced the bench defect");
}

/* An opaque string owns every column from its start to start + width.
 *
 * Bench, 2026-11-09: the FFT peak readout, redrawn in place each frame with a
 * changing value, read "500'5kHz": opaque glyphs wrote only glyph_w columns
 * but advanced by `advance`, so the gap columns kept the previous string's
 * pixels. The negative control counts the columns the glyph windows alone
 * cover and shows they leave holes for this very string. */
static void test_opaque_owns_gaps(void)
{
    const char *lbl = "500.5kHz";
    const uint16_t x0 = 40;

    cols_reset();
    uint16_t w = font_draw_string(x0, 0, lbl, 0xFFFF, 0x0000, &font_small);
    int holes = 0;
    for (uint16_t x = x0; x < x0 + w; x++) if (!col_owned[x]) holes++;
    TEST("opaque string paints every column it spans");
    ASSERT(holes == 0 && w > 0, "gap columns between glyphs left unwritten");

    cols_reset();
    font_draw_string(x0, 0, lbl, 0xFFFF, 0xFFFF, &font_small);
    int touched = 0;
    for (uint16_t x = 0; x < LCD_WIDTH; x++) touched += col_owned[x];
    TEST("transparent string writes no background");
    ASSERT(touched == 0, "transparent draw filled background");

    /* Negative control: glyph windows alone (the old behaviour). */
    int old_holes = 0;
    for (const char *c = lbl; *c; c++) {
        uint8_t i = font_small.charmap[*c - font_small.first_char];
        old_holes += font_small.advances[i] - font_small.widths[i];
    }
    TEST("negative control: glyph windows alone leave gaps");
    ASSERT(old_holes > 0, "old rule would not have reproduced the bench defect");
}

/* font_string_column() must agree with what font_draw_string() actually
 * draws, pixel for pixel: the FFT view composites labels from it. Rendered
 * transparent (fg == bg), so only foreground pixels reach the stub. */
static void test_string_column(void)
{
    static const char *const strs[] = {
        "-20", "-100", "0", "LIVE CH1  pk 1.00kHz", "Hann", "Fund", "H2",
        "12.5kHz", "--", "MiXeD casE 0123456789", "a\x01b",  /* \x01: no glyph */
    };
    const font_t *const fonts[] = { &font_small, &font_medium, &font_large };
    const char *const fnames[] = { "font_small", "font_medium", "font_large" };
    char buf[96];
    for (unsigned f = 0; f < 3; f++) {
        unsigned bad = 0, cols = 0, fg = 0;
        for (unsigned i = 0; i < sizeof(strs) / sizeof(strs[0]); i++) {
            memset(cap, 0, sizeof(cap));
            cap_on = 1;
            uint16_t w = font_draw_string(0, 0, strs[i], 0xFFFF, 0xFFFF, fonts[f]);
            cap_on = 0;
            for (unsigned dx = 0; dx < (unsigned)w + 4u && dx < LCD_WIDTH; dx++) {
                uint32_t bits = font_string_column(strs[i], (uint16_t)dx, fonts[f]);
                cols++;
                for (unsigned r = 0; r < 32; r++) {
                    unsigned want = (r < fonts[f]->height) ? cap[r][dx] : 0u;
                    unsigned got = (bits >> r) & 1u;
                    fg += want;
                    if (want != got) bad++;
                }
            }
        }
        snprintf(buf, sizeof(buf), "%s: column == drawn (%u cols, %u fg px)", fnames[f], cols, fg);
        TEST(buf);
        ASSERT(bad == 0 && fg > 0, "font_string_column() disagrees with font_draw_string()");
    }
    TEST("font_xlarge (39 rows > 32): column is 0");
    ASSERT(font_string_column("8", 2, &font_xlarge) == 0u, "tall font should return 0");
}

/* Every glyph of every font, drawn opaque, matches its bitmap pixel for
 * pixel, gap columns included.
 *
 * 2026-12-16 (EXP-95): opaque glyphs went from one lcd_write_data() per
 * pixel to bands of rows expanded in RAM and blitted. The reference decode
 * here is independent of font.c's: row-major, MSB first, (w + 7) / 8 bytes a
 * row. Drawn at an odd x so no alignment is assumed, with a colour pair that
 * is neither 0 nor 0xFFFF. The negative control decodes LSB first and must
 * disagree, so the comparison can see a bit-order mistake; the 70-row meter
 * digits must take more than one band, so the band seam is covered. */
static unsigned glyph_mismatch(const font_t *f, uint8_t idx, unsigned x0, unsigned y0,
                               unsigned short fg, unsigned short bg, int lsb_first)
{
    unsigned w = f->widths[idx], adv = f->advances[idx], bpr = (w + 7u) / 8u, bad = 0;
    const uint8_t *g = &f->data[f->offsets[idx]];
    for (unsigned r = 0; r < f->height; r++)
        for (unsigned c = 0; c < adv; c++) {
            unsigned short want = bg;
            if (c < w) {
                uint8_t b = g[r * bpr + c / 8u];
                unsigned bit = lsb_first ? (b >> (c % 8u)) & 1u : (b >> (7u - c % 8u)) & 1u;
                want = bit ? fg : bg;
            }
            if (fb[y0 + r][x0 + c] != want) bad++;
        }
    return bad;
}

static void test_opaque_pixels(void)
{
    const font_t *const fonts[] = { &font_small, &font_medium, &font_large,
                                    &font_xlarge, &font_huge, &font_unit };
    const char *const fnames[] = { "font_small", "font_medium", "font_large",
                                   "font_xlarge", "font_huge", "font_unit" };
    const unsigned short fg = 0x5AA5, bg = 0x1234;
    const unsigned x0 = 7, y0 = 3;
    char buf[96];
    unsigned long lsb_bad = 0, huge_blits = 0;
    for (unsigned f = 0; f < 6; f++) {
        unsigned bad = 0, glyphs = 0, set = 0;
        for (unsigned code = fonts[f]->first_char; code <= fonts[f]->last_char; code++) {
            uint8_t idx = fonts[f]->charmap[code - fonts[f]->first_char];
            if (idx == 0xFF || idx >= fonts[f]->num_glyphs) continue;
            memset(fb, 0, sizeof(fb));
            blits = 0;
            uint8_t adv = font_draw_char((uint16_t)x0, (uint16_t)y0, (char)code, fg, bg, fonts[f]);
            glyphs++;
            bad += glyph_mismatch(fonts[f], idx, x0, y0, fg, bg, 0);
            lsb_bad += glyph_mismatch(fonts[f], idx, x0, y0, fg, bg, 1);
            for (unsigned r = 0; r < fonts[f]->height; r++)
                for (unsigned c = 0; c < adv; c++) set += (fb[y0 + r][x0 + c] == fg);
            if (fonts[f] == &font_huge && blits > huge_blits) huge_blits = blits;
        }
        snprintf(buf, sizeof(buf), "%s: %u glyphs pixel-exact (%u fg px)", fnames[f], glyphs, set);
        TEST(buf);
        ASSERT(bad == 0 && glyphs > 0 && set > 0, "opaque glyph differs from its bitmap");
    }
    TEST("negative control: LSB-first decode disagrees");
    ASSERT(lsb_bad > 0, "comparison cannot see a bit-order mistake");
    snprintf(buf, sizeof(buf), "font_huge glyphs span bands (max %lu blits)", huge_blits);
    TEST(buf);
    ASSERT(huge_blits > 1, "the band seam was never exercised");
}

int main(void)
{
    printf("=== Font System Tests ===\n\n");

    printf("[Font struct integrity]\n");
    test_font_struct(&font_small,  "font_small",  12);
    test_font_struct(&font_medium, "font_medium", 16);
    test_font_struct(&font_large,  "font_large",  24);
    test_font_struct(&font_xlarge, "font_xlarge", 39);

    printf("\n[String width measurement]\n");
    test_string_width();

    printf("\n[Drawing return values]\n");
    test_draw_returns_width();

    printf("\n[Edge clipping]\n");
    test_right_aligned_edge_label();

    printf("\n[Opaque background]\n");
    test_opaque_owns_gaps();

    printf("\n[Opaque pixels]\n");
    test_opaque_pixels();

    printf("\n[Column extraction]\n");
    test_string_column();

    printf("\n=== Results: %d/%d passed ===\n", tests_passed, tests_run);
    return (tests_passed == tests_run) ? 0 : 1;
}
