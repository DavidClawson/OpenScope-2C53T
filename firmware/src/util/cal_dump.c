/*
 * cal_dump.c — read-only report on MCU flash 0x08006000..0x08006FFF.
 *
 * See cal_dump.h for why this exists and why it is safe. Short version: it
 * reads 4 KB, draws them, and hands them to a PC that asks over USB
 * (cal_serve.h). It writes nothing to flash, ever.
 *
 * Runs BEFORE the scheduler, so: no FreeRTOS calls, no queues, no tasks. Just
 * the LCD, the font renderer, the USB interrupt, and a busy-wait that feeds the
 * watchdog and answers USB commands.
 */

#include "cal_dump.h"

#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>

#include "lcd.h"
#include "font.h"
#include "theme.h"
#include "cal_serve.h"
#include "usb_debug.h"

#ifndef EMULATOR_BUILD
#include "at32f403a_407.h"
#endif

/* ── colours: fixed, not themed. A diagnostic should look the same for
 * everyone reporting results, so screenshots are comparable. ── */
#define BG        0x0000  /* black  */
#define FG        0xFFFF  /* white  */
#define DIM       0x8410  /* grey   */
#define GOOD      0x07E0  /* green  */
#define WARN      0xFD20  /* orange */
#define HOT       0xF800  /* red    */

#define LINE_H    13
#define PAGE_MS   5000u

/* Free line at the bottom of the summary page. */
#define USB_LINE_Y  222

static cal_serve_t s_serve;

#ifndef EMULATOR_BUILD
#define MCU_UID_BASE  0x1FFFF7E8u   /* 96-bit unique device ID */

/* Only the USB interrupt may run in this image. Guest images are entered by a
 * jump from the factory bootloader, not a reset, so whatever it left enabled
 * would land in FreeRTOS handlers that have no scheduler behind them. */
static void usb_start(void)
{
    __disable_irq();
    SysTick->CTRL = 0;
    for (unsigned i = 0; i < 8u; i++) {
        NVIC->ICER[i] = 0xFFFFFFFFu;
        NVIC->ICPR[i] = 0xFFFFFFFFu;
    }
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;
    usb_debug_init();
    __set_BASEPRI(0);   /* EXP-100: a raised BASEPRI masks the USB interrupt */
    __enable_irq();
    usb_debug_raw_attach();
}

static void usb_poll(void)
{
    uint8_t buf[64];
    uint16_t n = usb_debug_raw_read(buf);
    if (n > 0) cal_serve_feed(&s_serve, buf, n);
}
#endif

/* "sent" is all the device can know. Whether the file is good is for the PC
 * script to say, after it has read the page twice and checked the CRC32. */
static void draw_usb_line(bool force)
{
    static int32_t shown;
    int32_t now = s_serve.dumps_sent > 0 ? (int32_t)s_serve.dumps_sent
                                         : (usb_debug_connected() ? 0 : -1);
    if (!force && now == shown) return;
    shown = now;

    char buf[48];
    if (now > 0)
        snprintf(buf, sizeof(buf), "USB: page sent %ldx, see the PC    ", (long)now);
    else
        snprintf(buf, sizeof(buf), "%s", now == 0 ? "USB: connected, ready to back up   "
                                                  : "USB: plug into a PC to back up     ");
    font_draw_string(4, USB_LINE_Y, buf, now >= 0 ? GOOD : WARN, BG, &font_small);
}

/* ────────────────────────────────────────────────────────────────────
 * Pre-scheduler wait that answers USB. The IWDG may already be running (it
 * cannot be stopped once started and survives a system reset), so a long wait
 * must feed it or the device resets mid-report. On a hex page, returns early
 * once a dump has been sent, so the summary can say so.
 * ──────────────────────────────────────────────────────────────────── */
static void wait_serving(uint32_t ms, bool on_summary)
{
#ifndef EMULATOR_BUILD
    uint32_t sent = s_serve.dumps_sent;
    while (ms--) {
        wdt_counter_reload();
        usb_poll();
        if (on_summary) draw_usb_line(false);
        else if (s_serve.dumps_sent != sent) return;
        /* ~240 MHz, ~4 cycles per iteration of this empty volatile loop. */
        for (volatile uint32_t i = 0; i < 60000u; i++) { }
    }
#else
    (void)ms; (void)on_summary;
#endif
}

/* ── CRC32 (IEEE 802.3, reflected) — computed bitwise to avoid a 1 KB table
 * in a diagnostic image. 4 KB at 240 MHz is imperceptible. ── */
static uint32_t crc32_of(const volatile uint8_t *p, uint32_t len)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < len; i++) {
        crc ^= (uint32_t)p[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
    }
    return ~crc;
}

typedef struct {
    uint32_t non_ff;        /* bytes that are not 0xFF (erased state)      */
    uint32_t non_00;        /* bytes that are not 0x00                     */
    int32_t  first_non_ff;  /* offset of first non-erased byte, -1 if none */
    int32_t  last_non_ff;
    uint32_t crc;
    bool     chunk_used[16];/* per 256-byte chunk: contains a non-FF byte  */
} cal_stats_t;

static void cal_scan(const volatile uint8_t *p, cal_stats_t *s)
{
    s->non_ff = 0;
    s->non_00 = 0;
    s->first_non_ff = -1;
    s->last_non_ff = -1;
    for (int i = 0; i < 16; i++) s->chunk_used[i] = false;

    for (uint32_t i = 0; i < CAL_DUMP_LEN; i++) {
        uint8_t v = p[i];
        if (v != 0xFFu) {
            s->non_ff++;
            if (s->first_non_ff < 0) s->first_non_ff = (int32_t)i;
            s->last_non_ff = (int32_t)i;
            s->chunk_used[i >> 8] = true;
        }
        if (v != 0x00u) s->non_00++;
    }
    s->crc = crc32_of(p, CAL_DUMP_LEN);
}

/* ────────────────────────────────────────────────────────────────────
 * Page 0 — the verdict. This is the page a user photographs and posts.
 * ──────────────────────────────────────────────────────────────────── */
/* Byte-exact archived copy of unit #1's page (see cal_reference.c). Lets the
 * device report WHAT CHANGED rather than making a human diff hex on an LCD. */
extern const uint8_t cal_reference_page[4096];

static void draw_summary(const cal_stats_t *s)
{
    char buf[64];
    uint16_t y = 4;

    lcd_clear(BG);
    font_draw_string(4, y, "MCU saved-config sector", FG, BG, &font_medium);
    y += 18;
    snprintf(buf, sizeof(buf), "0x%08lX  +%lu bytes",
             (unsigned long)CAL_DUMP_BASE, (unsigned long)CAL_DUMP_LEN);
    font_draw_string(4, y, buf, DIM, BG, &font_small);
    y += LINE_H + 4;

    /* Verdict. "blank" is a real result, not a failure — it says either this
     * platform has no per-device cal, or ours was erased before anyone looked. */
    const char *verdict;
    uint16_t vc;
    if (s->non_ff == 0) {
        verdict = "BLANK (all 0xFF, erased)";
        vc = WARN;
    } else if (s->non_00 == 0) {
        verdict = "ALL ZERO (written, not erased)";
        vc = WARN;
    } else {
        verdict = "POPULATED - data present";
        vc = GOOD;
    }
    font_draw_string(4, y, verdict, vc, BG, &font_medium);
    y += 20;

    snprintf(buf, sizeof(buf), "non-FF: %lu / %lu bytes",
             (unsigned long)s->non_ff, (unsigned long)CAL_DUMP_LEN);
    font_draw_string(4, y, buf, FG, BG, &font_small); y += LINE_H;

    if (s->first_non_ff >= 0) {
        snprintf(buf, sizeof(buf), "range:  0x%03lX .. 0x%03lX",
                 (unsigned long)s->first_non_ff, (unsigned long)s->last_non_ff);
        font_draw_string(4, y, buf, FG, BG, &font_small); y += LINE_H;
    }

    /* The number to report. One value identifies the sector's content, so
     * "do different units differ?" is answerable without shipping dumps. */
    snprintf(buf, sizeof(buf), "CRC32:  %08lX", (unsigned long)s->crc);
    font_draw_string(4, y, buf, GOOD, BG, &font_small);
    y += LINE_H + 6;

    font_draw_string(4, y, "256B chunks (# used, . erased):", DIM, BG, &font_small);
    y += LINE_H;
    char map[17];
    for (int i = 0; i < 16; i++) map[i] = s->chunk_used[i] ? '#' : '.';
    map[16] = '\0';
    font_draw_string(4, y, map, FG, BG, &font_medium);
    y += 20;

    /* ── Diff against the archived page ──
     * The live page having MORE non-FF bytes than the archive means something
     * rewrote it after 2026-06-12 — almost certainly stock, during the July/
     * August bench sessions, since stock rewrites this whole page whenever its
     * settings change. The question that actually matters is not "did it
     * change" but "did the CALIBRATION change, or only settings bytes". Stock
     * writes compiled-in defaults over this page when it judges the sentinel
     * invalid, so a wholesale cal loss is a real (if unlikely) possibility. */
    const volatile uint8_t *live = (const volatile uint8_t *)CAL_DUMP_BASE;
    uint32_t ndiff = 0;
    int32_t first_diff = -1, last_diff = -1;
    for (uint32_t i = 0; i < CAL_DUMP_LEN; i++) {
        if (live[i] != cal_reference_page[i]) {
            ndiff++;
            if (first_diff < 0) first_diff = (int32_t)i;
            last_diff = (int32_t)i;
        }
    }

    if (ndiff == 0) {
        font_draw_string(4, y, "MATCHES 2026-06-12 archive", GOOD, BG, &font_small);
        y += LINE_H;
    } else {
        snprintf(buf, sizeof(buf), "DIFFERS: %lu B  0x%03lX..0x%03lX",
                 (unsigned long)ndiff, (unsigned long)first_diff,
                 (unsigned long)last_diff);
        font_draw_string(4, y, buf, WARN, BG, &font_small);
        y += LINE_H;
    }

    /* Per-region diff — the number that actually matters.
     *
     * Page layout, decoded from the archived copy:
     *   0x000-0x02F  header + settings (signature 0x55 at 0)
     *   0x030-0x0AF  CALIBRATION block A (uint16 pairs, ~1600-1716)
     *   0x0B0-0x12F  CALIBRATION block B (uint16 pairs, ~3195-3306)
     *   0x130-0x1FF  tail: zeros, then words that look like RAM POINTERS
     *                (0x2002xxxx) — the part of stock's 512-byte staging buffer
     *                beyond its 0x130-byte settings struct. NOT calibration, but
     *                not random per-write noise either: on the never-flashed
     *                unit #3 it is byte-identical to unit #1's 2026-06-12
     *                archive (0/208 bytes differ, pointers included), so it is
     *                the same content on two independent units. Stock's
     *                own later saves do change it (unit #1 live differed ~124/208
     *                on 2026-08-14), so a tail difference means "stock re-saved
     *                its settings", never "the calibration moved".
     *                (Issue #28; scripts/cal_page_decode.py decodes and diffs.)
     *
     * A whole-page byte count conflates the tail with the data we care about.
     * Splitting it is the difference between "settings changed" and "stock
     * overwrote the calibration with its compiled-in defaults". */
    static const struct { uint32_t lo, hi; const char *name; } regions[] = {
        { 0x000, 0x030, "hdr/settings" },
        { 0x030, 0x130, "CALIBRATION"  },
        { 0x130, 0x200, "tail(not cal)"},
    };
    for (unsigned r = 0; r < 3; r++) {
        uint32_t n = 0;
        for (uint32_t i = regions[r].lo; i < regions[r].hi; i++)
            if (live[i] != cal_reference_page[i]) n++;
        uint32_t span = regions[r].hi - regions[r].lo;
        snprintf(buf, sizeof(buf), "  %-13s %lu/%lu",
                 regions[r].name, (unsigned long)n, (unsigned long)span);
        /* Calibration is the only row where non-zero is alarming. */
        uint16_t c = (r == 1) ? (n ? HOT : GOOD) : DIM;
        font_draw_string(4, y, buf, c, BG, &font_small);
        y += LINE_H;
    }
    y += 4;

    font_draw_string(4, y, "READ-ONLY. Nothing was written.", DIM, BG, &font_small);
    y += LINE_H;
    font_draw_string(4, y, "Report the CRC32 on issue #12.", DIM, BG, &font_small);
}

/* ────────────────────────────────────────────────────────────────────
 * Hex pages — only for chunks that contain data. Paging through 15 screens
 * of 0xFF helps nobody.
 * ──────────────────────────────────────────────────────────────────── */
static void draw_hex_chunk(const volatile uint8_t *p, int chunk)
{
    char buf[80];
    uint16_t y = 4;

    lcd_clear(BG);
    snprintf(buf, sizeof(buf), "0x%08lX  chunk %d/16",
             (unsigned long)(CAL_DUMP_BASE + (uint32_t)chunk * 256u), chunk);
    font_draw_string(4, y, buf, WARN, BG, &font_small);
    y += LINE_H + 2;

    /* 256 bytes as 16 rows of 16. */
    for (int row = 0; row < 16; row++) {
        uint32_t off = (uint32_t)chunk * 256u + (uint32_t)row * 16u;
        int n = snprintf(buf, sizeof(buf), "%03lX ", (unsigned long)off);
        for (int col = 0; col < 16; col++)
            n += snprintf(buf + n, sizeof(buf) - (size_t)n, "%02X", p[off + (uint32_t)col]);
        font_draw_string(2, y, buf, FG, BG, &font_small);
        y += LINE_H;
    }
}

void cal_dump_run(void)
{
    /* const volatile: the compiler may not cache it, and cannot be talked into
     * writing through it. */
    const volatile uint8_t *p = (const volatile uint8_t *)CAL_DUMP_BASE;

    cal_stats_t s;
    cal_scan(p, &s);

#ifndef EMULATOR_BUILD
    cal_serve_init(&s_serve, p, CAL_DUMP_LEN, CAL_DUMP_BASE,
                   (const volatile uint8_t *)MCU_UID_BASE, usb_debug_raw_write);
    usb_start();
#endif

    for (;;) {
        uint32_t sent = s_serve.dumps_sent;

        draw_summary(&s);
        draw_usb_line(true);
        wait_serving(PAGE_MS, true);

        for (int c = 0; c < 16; c++) {
            if (!s.chunk_used[c]) continue;   /* skip erased chunks */
            if (s_serve.dumps_sent != sent) break;   /* back to the summary */
            draw_hex_chunk(p, c);
            wait_serving(PAGE_MS, false);
        }
    }
}
