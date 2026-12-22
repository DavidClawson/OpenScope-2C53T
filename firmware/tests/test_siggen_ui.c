/*
 * The signal generator screen. "OUTPUT OFF" used to run into the bottom bar
 * and the key hints were drawn below the last row. Every string is recorded
 * as it is drawn, for every waveform and both output states, and must:
 *
 *   1. stay inside its area (the panel's rows 16-223, or the bottom bar);
 *   2. not touch another string, or the waveform.
 *
 * And the top bar's generator sign must be redrawn with the screen.
 *
 * Build: make test-siggen-ui
 */
#include <stdio.h>
#include <string.h>
#include "lcd.h"
#include "font.h"

typedef struct { int x0, y0, x1, y1; char s[64]; } box_t;
static box_t box[32];
static int boxes, wave_bottom;

static uint16_t record(uint16_t x, uint16_t y, const char *s, uint16_t fg, uint16_t bg, const font_t *f)
{
    (void)fg; (void)bg;
    int w = font_string_width(s, f);
    box_t *b = &box[boxes++];
    *b = (box_t){ x, y, x + w - 1, y + f->height - 1, "" };
    snprintf(b->s, sizeof b->s, "%s", s);
    return (uint16_t)w;
}
#define font_draw_string record
/* The real screen code. Only the pieces it calls are linked or stubbed. */
#include "../src/ui/siggen_ui.c"
#undef font_draw_string

void lcd_set_pixel(uint16_t x, uint16_t y, uint16_t c) { (void)x; (void)c; if (y > wave_bottom) wave_bottom = y; }
void lcd_set_window(uint16_t x, uint16_t y, uint16_t w, uint16_t h) { (void)x; (void)y; (void)w; (void)h; }
void lcd_write_data(uint16_t d) { (void)d; }
void lcd_blit_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t *p) { (void)x; (void)y; (void)w; (void)h; (void)p; }
void lcd_fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t c) { (void)x; (void)y; (void)w; (void)h; (void)c; }

static int signs;
void draw_gen_sign(void) { signs++; }

static unsigned checks, fails;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL "); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void)
{
    for (int wave = 0; wave < SIGGEN_WAVEFORM_COUNT; wave++)
        for (int on = 0; on < 2; on++) {
            siggen_config_t cfg = { (siggen_waveform_t)wave, 25000.0f, 3.3f, 0.0f, 90, on };
            siggen_init(&cfg);
            boxes = signs = 0;
            wave_bottom = 0;
            draw_siggen_screen(0);
            int panel = boxes;
            CHECK(signs == 1, "wave %d: generator sign drawn %d times, want 1", wave, signs);
            CHECK(panel == 9, "wave %d: %d strings on the panel, want 9", wave, panel);
            draw_siggen_hints();
            CHECK(boxes == panel + 1, "wave %d: no key hints", wave);
            for (int i = 0; i < boxes; i++) {
                const box_t *a = &box[i];
                int top = i < panel ? 16 : LCD_HEIGHT - 16, bottom = i < panel ? LCD_HEIGHT - 17 : LCD_HEIGHT - 1;
                CHECK(a->x1 < LCD_WIDTH && a->y0 >= top && a->y1 <= bottom,
                      "\"%s\" covers x %d-%d, rows %d-%d; it has rows %d-%d", a->s, a->x0, a->x1, a->y0, a->y1, top, bottom);
                CHECK(a->y0 > wave_bottom, "\"%s\" starts in the waveform (row %d, waveform to %d)", a->s, a->y0, wave_bottom);
                for (int j = 0; j < i; j++) {
                    const box_t *b = &box[j];
                    CHECK(a->x1 < b->x0 || b->x1 < a->x0 || a->y1 < b->y0 || b->y1 < a->y0, "\"%s\" touches \"%s\"", a->s, b->s);
                }
            }
        }
    printf("siggen screen: %u checks, %u failed\n", checks, fails);
    return fails != 0;
}
