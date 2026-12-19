/*
 * Test: the LCD driver's fast paths (2026-12-16).
 *
 * lcd.c writes every pixel twice: to the panel, and to a 4-bit "shadow" that
 * `screen dump` / scripts/screenshot.py read back. The fast paths added for
 * the display work (window cache, fill and blit without per-pixel calls, the
 * one-column blit) must leave BOTH exactly as the per-pixel code did.
 *
 * lcd.c is compiled in here with LCD_HOST_BUS, so its bus stores reach an
 * ST7789 model (CASET/RASET/RAMWR, address counter with wrap). Random drawing
 * sequences run through the public API, and after each step:
 *   - the panel model must equal a reference frame drawn naively, and
 *   - every shadow nibble must equal the nearest palette colour of that
 *     frame, which is what the original per-pixel shadow stored.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define LCD_HOST_BUS 1
void delay_ms(uint32_t ms) { (void)ms; }
#include "../src/drivers/lcd.c"

/* ── ST7789 model ─────────────────────────────────────────────────────── */
static uint16_t panel[LCD_HEIGHT][LCD_WIDTH];
static uint16_t p_xs, p_xe = LCD_WIDTH - 1, p_ys, p_ye = LCD_HEIGHT - 1;
static uint16_t p_cx, p_cy;
static uint8_t  p_cmd, p_nparam;
static uint16_t p_param[4];
static unsigned long p_cmds, p_writes;

void lcd_host_bus_cmd(uint16_t v)
{
    p_cmd = (uint8_t)v;
    p_nparam = 0;
    p_cmds++;
    if (p_cmd == ST7789_RAMWR) { p_cx = p_xs; p_cy = p_ys; }
}

void lcd_host_bus_dat(uint16_t v)
{
    if (p_cmd == ST7789_CASET || p_cmd == ST7789_RASET) {
        if (p_nparam < 4) p_param[p_nparam++] = (uint16_t)(v & 0xFFu);
        if (p_nparam == 4) {
            uint16_t a = (uint16_t)((p_param[0] << 8) | p_param[1]);
            uint16_t b = (uint16_t)((p_param[2] << 8) | p_param[3]);
            if (p_cmd == ST7789_CASET) { p_xs = a; p_xe = b; }
            else                       { p_ys = a; p_ye = b; }
        }
        return;
    }
    if (p_cmd != ST7789_RAMWR) return;          /* MADCTL etc.: ignored */
    if (p_cx < LCD_WIDTH && p_cy < LCD_HEIGHT) panel[p_cy][p_cx] = v;
    p_writes++;
    if (++p_cx > p_xe) {
        p_cx = p_xs;
        if (++p_cy > p_ye) p_cy = p_ys;
    }
}

/* ── reference frame: the obvious semantics of each call ──────────────── */
static uint16_t ref[LCD_HEIGHT][LCD_WIDTH];

static void ref_fill(int x, int y, int w, int h, uint16_t c)
{
    if (x >= LCD_WIDTH || y >= LCD_HEIGHT) return;
    for (int r = y; r < y + h && r < LCD_HEIGHT; r++)
        for (int q = x; q < x + w && q < LCD_WIDTH; q++) ref[r][q] = c;
}

static void ref_blit(int x, int y, int w, int h, const uint16_t *px)
{
    if (!w || !h || x >= LCD_WIDTH || y >= LCD_HEIGHT) return;
    for (int r = 0; r < h && y + r < LCD_HEIGHT; r++)
        for (int q = 0; q < w && x + q < LCD_WIDTH; q++) ref[y + r][x + q] = px[r * w + q];
}

/* ── checks ───────────────────────────────────────────────────────────── */
static int fails;
static unsigned long checked_px;

static int check(const char *what, int step)
{
    int bad_panel = 0, bad_shadow = 0;
    for (int y = 0; y < LCD_HEIGHT; y++) {
        for (int x = 0; x < LCD_WIDTH; x++) {
            if (panel[y][x] != ref[y][x]) bad_panel++;
            uint8_t b = lcd_shadow[y][x >> 1];
            uint8_t got = (x & 1) ? (b & 0x0F) : (b >> 4);
            if (got != lcd_shadow_palette_search(ref[y][x])) bad_shadow++;
        }
    }
    checked_px += (unsigned long)LCD_WIDTH * LCD_HEIGHT;
    if (bad_panel || bad_shadow) {
        printf("  FAIL %s step %d: %d panel px, %d shadow px differ\n",
               what, step, bad_panel, bad_shadow);
        fails++;
        return 1;
    }
    return 0;
}

static uint32_t rng = 12345u;
static uint32_t rnd(uint32_t n) { rng = rng * 1103515245u + 12345u; return (rng >> 8) % n; }

/* Colours: the palette, near-misses of it, and arbitrary ones, so the
 * palette cache is exercised on hits, collisions and nearest matches. */
static uint16_t rnd_color(void)
{
    switch (rnd(3)) {
    case 0:  return lcd_shadow_palette[rnd(16)];
    case 1:  return (uint16_t)(lcd_shadow_palette[rnd(16)] ^ (1u << rnd(16)));
    default: return (uint16_t)rnd(0x10000);
    }
}

static int rnd_pos(int lim) { return rnd(10) == 0 ? (int)(lim - 1 - rnd(4)) : (int)rnd((uint32_t)lim); }

static void run_sequence(const char *name, int steps, int ops_mask)
{
    static uint16_t buf[LCD_WIDTH * LCD_HEIGHT];
    for (int i = 0; i < steps; i++) {
        int op;
        do op = (int)rnd(6); while (!(ops_mask & (1 << op)));
        int x = rnd_pos(LCD_WIDTH), y = rnd_pos(LCD_HEIGHT);
        int w = 1 + (int)rnd(rnd(4) == 0 ? LCD_WIDTH : 40);
        int h = 1 + (int)rnd(rnd(4) == 0 ? LCD_HEIGHT : 40);
        switch (op) {
        case 0: {                                   /* fill */
            uint16_t c = rnd_color();
            lcd_fill_rect((uint16_t)x, (uint16_t)y, (uint16_t)w, (uint16_t)h, c);
            ref_fill(x, y, w, h, c);
            break; }
        case 1: {                                   /* blit, any shape */
            uint16_t c = rnd_color();
            for (int k = 0; k < w * h; k++) buf[k] = (rnd(5) == 0) ? rnd_color() : c;
            lcd_blit_rect((uint16_t)x, (uint16_t)y, (uint16_t)w, (uint16_t)h, buf);
            ref_blit(x, y, w, h, buf);
            break; }
        case 2: {                                   /* blit one column, FFT-style */
            uint16_t top = rnd_color(), bar = rnd_color();
            int split = (int)rnd((uint32_t)h + 1);
            for (int k = 0; k < h; k++) buf[k] = k < split ? top : bar;
            if (rnd(3) == 0) buf[rnd((uint32_t)h)] = rnd_color();   /* a grid dot */
            lcd_blit_rect((uint16_t)x, (uint16_t)y, 1, (uint16_t)h, buf);
            ref_blit(x, y, 1, h, buf);
            break; }
        case 3: {                                   /* single pixel */
            uint16_t c = rnd_color();
            lcd_set_pixel((uint16_t)x, (uint16_t)y, c);
            if (x < LCD_WIDTH && y < LCD_HEIGHT) ref[y][x] = c;
            break; }
        case 4: {                                   /* window + per-pixel writes (opaque text) */
            if (x + w > LCD_WIDTH) w = LCD_WIDTH - x;
            if (y + h > LCD_HEIGHT) h = LCD_HEIGHT - y;
            lcd_set_window((uint16_t)x, (uint16_t)y, (uint16_t)w, (uint16_t)h);
            for (int r = 0; r < h; r++)
                for (int q = 0; q < w; q++) {
                    uint16_t c = rnd_color();
                    lcd_write_data(c);
                    ref[y + r][x + q] = c;
                }
            break; }
        case 5: {                                   /* ranges set from outside set_window, */
            uint16_t a = (uint16_t)rnd(LCD_WIDTH), b = (uint16_t)rnd(LCD_HEIGHT);  /* as init does */
            lcd_write_cmd(rnd(2) ? ST7789_CASET : ST7789_RASET);
            lcd_write_data8(0); lcd_write_data8((uint8_t)(a & 0xFF));
            lcd_write_data8((uint8_t)(b >> 8)); lcd_write_data8((uint8_t)(b & 0xFF));
            lcd_write_cmd(ST7789_MADCTL);
            lcd_write_data8(0x60);
            break; }
        }
        if (check(name, i)) return;
    }
}

static void reset_all(void)
{
    memset(panel, 0, sizeof(panel));
    memset(ref, 0, sizeof(ref));
    lcd_shadow_clear();
    lcd_win_valid = false;
    p_xs = 0; p_xe = LCD_WIDTH - 1; p_ys = 0; p_ye = LCD_HEIGHT - 1; p_cmd = 0;
}

int main(void)
{
    printf("=== LCD fast paths: panel + shadow vs a naive frame ===\n");

    reset_all(); run_sequence("fill only", 400, 1 << 0);
    reset_all(); run_sequence("blit only", 400, 1 << 1);
    reset_all(); run_sequence("column blit only", 1500, 1 << 2);
    reset_all(); run_sequence("pixels only", 1500, 1 << 3);
    reset_all(); run_sequence("windows + writes", 400, 1 << 4);
    reset_all(); run_sequence("everything, mixed", 3000, 0x3F);
    reset_all(); run_sequence("blits + outside ranges", 1500, (1 << 1) | (1 << 2) | (1 << 5));

    /* The window cache must skip a range only when it is unchanged: a
     * column sweep at one height changes CASET every time and RASET never. */
    reset_all();
    unsigned long c0 = p_cmds;
    static uint16_t col[100];
    for (int x = 0; x < LCD_WIDTH; x++) {
        for (int k = 0; k < 100; k++) col[k] = (uint16_t)(x * 7 + k);
        lcd_blit_rect((uint16_t)x, 50, 1, 100, col);
        ref_blit(x, 50, 1, 100, col);
    }
    check("column sweep", 0);
    unsigned long sent = p_cmds - c0;
    printf("  column sweep: %lu commands for 320 windows (CASET+RAMWR each, RASET once)\n", sent);
    if (sent != 320u * 2u + 1u) { printf("  FAIL: expected %u\n", 320u * 2u + 1u); fails++; }

    printf("  %lu pixel comparisons, %lu panel writes\n", checked_px, p_writes);
    printf("=== %s ===\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
