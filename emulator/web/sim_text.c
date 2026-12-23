/* The simulator's text layer: the real fonts/font.c with a translation looked
 * up in front of it, and a list of the text on the screen for find_texts.py.
 *
 * The key is the English text as it is in the source: a literal, or the format
 * string of an snprintf. The firmware has no text ids yet (issue #124). A
 * translation arrives already encoded in the language's single-byte code page,
 * the way the firmware will store it. */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "sim_text.h"
#undef snprintf

#define font_draw_char          fw_draw_char
#define font_draw_string        fw_draw_string
#define font_draw_string_right  fw_draw_string_right
#define font_draw_string_center fw_draw_string_center
#define font_draw_string_box    fw_draw_string_box
#define font_string_width       fw_string_width
#define font_string_column      fw_string_column
#define font_has_glyphs         fw_has_glyphs
#include "../../firmware/src/fonts/font.c"
#undef font_draw_char
#undef font_draw_string
#undef font_draw_string_right
#undef font_draw_string_center
#undef font_draw_string_box
#undef font_string_width
#undef font_string_column
#undef font_has_glyphs

#include "glyphs.h"
#include "sim.h"

/* ---- the table ---------------------------------------------------------- */
#define SLOTS 2048u                     /* a power of two, far above the text count */
static struct { char *en, *tr; } table[SLOTS];
static unsigned used;

static unsigned slot_of(const char *s)
{
    uint32_t h = 2166136261u;
    for (const char *p = s; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    unsigned i = h % SLOTS;
    while (table[i].en && strcmp(table[i].en, s)) i = (i + 1) % SLOTS;
    return i;
}
static const char *tr(const char *s)
{
    if (!used) return s;
    const char *t = table[slot_of(s)].tr;
    return t ? t : s;
}

/* ---- fonts: ASCII from the firmware, 0x80-0xFF from glyphs.h ------------- */
static const font_t *const base[3] = { &font_small, &font_medium, &font_large };
static font_t merged[3];
static int page;                        /* 0 = none, else 1 + index in glyph_pages */

static const font_t *with_page(const font_t *f)
{
    if (page)
        for (int i = 0; i < 3; i++)
            if (f == base[i]) return &merged[i];
    return f;
}

static void *join(const void *a, size_t na, const void *b, size_t nb)
{
    char *p = malloc(na + nb);
    memcpy(p, a, na);
    memcpy(p + na, b, nb);
    return p;
}

static void merge(font_t *m, const font_t *f, const font_t *hi)
{
    const uint8_t last = (uint8_t)(f->num_glyphs - 1);
    const unsigned size = f->offsets[last] + f->height * ((f->widths[last] + 7u) / 8u);
    const unsigned n = f->num_glyphs, nh = hi->num_glyphs;
    uint16_t *off = malloc((n + nh) * sizeof *off);
    uint8_t *map = malloc(256);
    memset(map, 0xFF, 256);
    for (int c = f->first_char; c <= f->last_char; c++) map[c] = f->charmap[c - f->first_char];
    for (int c = hi->first_char; c <= hi->last_char; c++)
        if (hi->charmap[c - hi->first_char] != 0xFF) map[c] = (uint8_t)(n + hi->charmap[c - hi->first_char]);
    for (unsigned i = 0; i < n; i++)  off[i] = f->offsets[i];
    for (unsigned i = 0; i < nh; i++) off[n + i] = (uint16_t)(size + hi->offsets[i]);
    const unsigned hsize = hi->offsets[nh - 1] + hi->height * ((hi->widths[nh - 1] + 7u) / 8u);
    *m = (font_t){ f->height, 0, 255, (uint8_t)(n + nh), join(f->data, size, hi->data, hsize), off,
                   join(f->widths, n, hi->widths, nh), join(f->advances, n, hi->advances, nh), map };
}

/* Start a language: code page 0 (none), or 1 + its index in glyph_pages. */
void sim_text_clear(int new_page)
{
    static font_t all[GLYPH_PAGES][3];
    for (unsigned i = 0; i < SLOTS; i++) { free(table[i].en); free(table[i].tr); }
    memset(table, 0, sizeof table);
    used = 0;
    page = new_page;
    if (!page) return;
    if (!all[page - 1][0].data)
        for (int i = 0; i < 3; i++) merge(&all[page - 1][i], base[i], glyph_pages[page - 1][i]);
    memcpy(merged, all[page - 1], sizeof merged);
}

void sim_text_add(const char *en, const char *text)
{
    const unsigned i = slot_of(en);
    if (!table[i].en) {
        if (used >= SLOTS / 2) return;
        used++;
        table[i].en = strdup(en);
    }
    free(table[i].tr);
    table[i].tr = strdup(text);
}

/* Width in pixels, and -1 if a character has no glyph. font: 0-2. */
int sim_text_width(const char *encoded, int font)
{
    const font_t *f = with_page(base[font]);
    return fw_has_glyphs(encoded, f) ? fw_string_width(encoded, f) : -1;
}

/* ---- snprintf ------------------------------------------------------------ */
/* The last results, so that text drawn from a buffer can be traced back to
 * its English: the format, or for a plain "%s" the word that went in. */
static struct { char text[64], args[96], en[64]; int size; } made[128];
static unsigned made_n;

int sim_snprintf(char *buf, size_t size, const char *fmt, ...)
{
    char out[256], args[96] = "";
    const char *en = fmt;
    size_t n = 0;
    va_list ap;
    va_start(ap, fmt);
    for (const char *p = tr(fmt); *p && n < sizeof out - 1;) {
        if (*p != '%') { out[n++] = *p++; continue; }
        if (p[1] == '%') { out[n++] = '%'; p += 2; continue; }
        char spec[16], piece[128] = "";
        const size_t len = strspn(p + 1, "-+ #0123456789.lhz") + 2;
        if (len >= sizeof spec) abort();
        memcpy(spec, p, len);
        spec[len] = '\0';
        p += len;
        const bool lng = strchr(spec, 'l') || strchr(spec, 'z');
        switch (spec[len - 1]) {
        case 's': {
            const char *word = va_arg(ap, const char *);
            if (!strcmp(fmt, "%s")) en = word;
            snprintf(piece, sizeof piece, spec, tr(word));
            break;
        }
        case 'f': case 'g': snprintf(piece, sizeof piece, spec, va_arg(ap, double)); break;
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'c':
            if (lng) snprintf(piece, sizeof piece, spec, va_arg(ap, long));
            else     snprintf(piece, sizeof piece, spec, va_arg(ap, int));
            break;
        default: abort();               /* a conversion the firmware has not used before */
        }
        if (args[0]) strncat(args, "\x1f", sizeof args - strlen(args) - 1);
        snprintf(args + strlen(args), sizeof args - strlen(args), "%s", piece);
        for (const char *q = piece; *q && n < sizeof out - 1;) out[n++] = *q++;
    }
    va_end(ap);
    out[n] = '\0';
    if (size) {
        const size_t k = n < size ? n : size - 1;
        memcpy(buf, out, k);
        buf[k] = '\0';
        unsigned i;
        for (i = 0; i < 128; i++) if (!strcmp(made[i].en, en) && !strcmp(made[i].text, buf)) break;
        if (i == 128) i = made_n++ % 128;
        snprintf(made[i].text, sizeof made[i].text, "%s", buf);
        memcpy(made[i].args, args, sizeof args);
        snprintf(made[i].en, sizeof made[i].en, "%s", en);
        made[i].size = (int)size;
    }
    return (int)n;
}

/* ---- what is on the screen ----------------------------------------------- */
enum { LEFT, RIGHT, CENTER, BOX };
/* alt: the font the firmware switches to when the text is too wide, or -1. */
typedef struct { char en[64], args[96]; int how, at, x, y, w, h, box, font, size, alt; } text_t;
static text_t seen[96];
static int seen_n;

static void drop(int i) { seen[i] = seen[--seen_n]; }

/* A fill wipes the text it covers. Called by sim_lcd.c. */
void sim_text_wiped(int x, int y, int w, int h)
{
    for (int i = seen_n - 1; i >= 0; i--)
        if (seen[i].x >= x && seen[i].y >= y && seen[i].x + seen[i].w <= x + w && seen[i].y + seen[i].h <= y + h) drop(i);
}

static void note(const char *s, const font_t *f, int how, int at, int x, int y, int w, int box)
{
    int font = -1;
    for (int i = 0; i < 3; i++) if (f == base[i]) font = i;
    for (int i = seen_n - 1; i >= 0; i--)
        if (seen[i].y == y && seen[i].how == how && seen[i].at == at) drop(i);
    if (!*s || font < 0 || seen_n == 96) return;
    text_t *t = &seen[seen_n++];
    *t = (text_t){ .how = how, .at = at, .x = x, .y = y, .w = w, .h = f->height, .box = box, .font = font, .alt = -1 };
    snprintf(t->en, sizeof t->en, "%s", s);
    for (unsigned k = 0; k < 128; k++) {        /* newest first */
        const unsigned i = (made_n - 1 - k) % 128;
        if (strcmp(made[i].text, s)) continue;
        t->size = made[i].size;
        memcpy(t->en, made[i].en, sizeof t->en);
        if (strchr(t->en, '%')) memcpy(t->args, made[i].args, sizeof t->args);
        break;
    }
}

/* How wide text i may get: its box, or up to the next text or the edge. */
static int room(const text_t *t)
{
    if (t->how == BOX && t->box) return t->box;
    if (t->how == BOX) {                /* a strip label: 3 px before its value */
        int end = LCD_WIDTH;
        for (int i = 0; i < seen_n; i++)
            if (seen[i].y == t->y && seen[i].x > t->x && seen[i].x < end) end = seen[i].x;
        return end - 3 - t->x;
    }
    if (t->how == CENTER && t->alt >= 0) return LCD_WIDTH - 8;
    if (t->how == CENTER) return 2 * (t->at < LCD_WIDTH - t->at ? t->at : LCD_WIDTH - t->at);
    int lo = 0, hi = LCD_WIDTH;
    for (int i = 0; i < seen_n; i++) {
        const text_t *o = &seen[i];
        if (o == t || o->y + o->h - 2 <= t->y || t->y + t->h - 2 <= o->y) continue;
        if (o->x >= t->x + t->w && o->x - 2 < hi) hi = o->x - 2;
        if (o->x + o->w <= t->x && o->x + o->w + 2 > lo) lo = o->x + o->w + 2;
    }
    return t->how == LEFT ? hi - t->x : t->x + t->w - lo;
}

int sim_text_find(const char *en)
{
    for (int i = 0; i < seen_n; i++)
        if (!strcmp(seen[i].en, en))
            return seen[i].x | seen[i].y << 9 | (seen[i].w > 511 ? 511 : seen[i].w) << 17;
    return -1;
}

static void json(FILE *f, const char *name, const char *s)
{
    fprintf(f, "\"%s\":\"", name);
    for (; *s; s++)
        if (*s == '"' || *s == '\\') fprintf(f, "\\%c", *s);
        else if ((uint8_t)*s < 32) fprintf(f, "\\u%04x", *s);
        else fputc(*s, f);
    fprintf(f, "\",");
}

/* One JSON object a line for each text on the screen now. */
void sim_text_dump(FILE *f)
{
    for (int i = 0; i < seen_n; i++) {
        const text_t *t = &seen[i];
        fputc('{', f);
        json(f, "en", t->en);
        json(f, "args", t->args);
        fprintf(f, "\"font\":%d,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"room\":%d,\"size\":%d,\"alt\":%d}\n",
                t->font, t->x, t->y, t->w, t->h, room(t), t->size, t->alt);
    }
}

/* ---- font.h, as the firmware calls it ------------------------------------ */
uint8_t font_draw_char(uint16_t x, uint16_t y, char c, uint16_t fg, uint16_t bg, const font_t *f)
{
    return fw_draw_char(x, y, c, fg, bg, with_page(f));
}
uint16_t font_draw_string(uint16_t x, uint16_t y, const char *s, uint16_t fg, uint16_t bg, const font_t *f)
{
    const uint16_t w = fw_draw_string(x, y, tr(s), fg, bg, with_page(f));
    note(s, f, LEFT, x, x, y, w, 0);
    return w;
}
uint16_t font_draw_string_right(uint16_t xr, uint16_t y, const char *s, uint16_t fg, uint16_t bg, const font_t *f)
{
    const uint16_t w = fw_draw_string_right(xr, y, tr(s), fg, bg, with_page(f));
    note(s, f, RIGHT, xr, xr - w, y, w, 0);
    return w;
}
uint16_t font_draw_string_center(uint16_t xc, uint16_t y, const char *s, uint16_t fg, uint16_t bg, const font_t *f)
{
    const uint16_t w = fw_draw_string_center(xc, y, tr(s), fg, bg, with_page(f));
    note(s, f, CENTER, xc, xc - w / 2, y, w, 0);
    /* A page title (settings_ui.c draw_page_title). */
    if (f == &font_large && y == 20 && *s) seen[seen_n - 1].alt = 1;
    return w;
}
uint16_t font_draw_string_box(uint16_t x, uint16_t y, uint16_t w, const char *s, uint16_t fg, uint16_t bg,
                              const font_t *f, uint8_t align)
{
    const uint16_t tw = fw_draw_string_box(x, y, w, tr(s), fg, bg, with_page(f), align);
    const int lead = align == FONT_ALIGN_RIGHT ? w - tw : align == FONT_ALIGN_CENTER ? (w - tw) / 2 : 0;
    note(s, f, BOX, x, x + lead, y, tw, w);
    /* The meter's verdict box steps down to the small font (meter_ui.c LIM_BOX). */
    if (align == FONT_ALIGN_CENTER && x == 216 && w == 100 && seen_n && seen[seen_n - 1].at == x) {
        seen[seen_n - 1].box = w - 4;
        seen[seen_n - 1].alt = 0;
    }
    /* A measurement strip label's box is as wide as the label, and the value
     * gets the rest of the cell (scope_strip.c). */
    if (align == FONT_ALIGN_RIGHT && w == tw + 1 && seen_n && seen[seen_n - 1].at == x) seen[seen_n - 1].box = 0;
    /* A popup's box grows with its text (scope_ui.c popup_rect), and it keeps
     * 31 letters. */
    if (align == FONT_ALIGN_CENTER && w == tw + 22 && seen_n && seen[seen_n - 1].at == x) {
        text_t *t = &seen[seen_n - 1];
        t->box = LCD_WIDTH - 28;
        if (f == &font_large) t->alt = 1;
        if (!t->size || t->size > 32) t->size = 32;
    }
    return tw;
}
uint16_t font_string_width(const char *s, const font_t *f)  { return fw_string_width(tr(s), with_page(f)); }
bool     font_has_glyphs(const char *s, const font_t *f)    { return fw_has_glyphs(tr(s), with_page(f)); }
uint32_t font_string_column(const char *s, uint16_t dx, const font_t *f) { return fw_string_column(tr(s), dx, with_page(f)); }
