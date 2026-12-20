/* cal_serve.c - see cal_serve.h. No hardware access and no writes to flash. */

#include "cal_serve.h"

#include <stdio.h>
#include <string.h>

#include "cal_backup_core.h"

#define CHUNK 64u   /* one USB full-speed packet */

void cal_serve_init(cal_serve_t *s, const volatile uint8_t *page, uint32_t page_len,
                    uint32_t page_addr, const volatile uint8_t *uid,
                    cal_serve_write_fn write)
{
    memset(s, 0, sizeof(*s));
    s->page = page;
    s->page_len = page_len;
    s->page_addr = page_addr;
    s->uid = uid;
    s->write = write;
}

static bool send_str(const cal_serve_t *s, const char *str)
{
    return s->write((const uint8_t *)str, (uint32_t)strlen(str));
}

static uint32_t read_chunk(const cal_serve_t *s, uint32_t off, uint8_t buf[CHUNK])
{
    uint32_t n = s->page_len - off;
    if (n > CHUNK) n = CHUNK;
    for (uint32_t i = 0; i < n; i++) buf[i] = s->page[off + i];
    return n;
}

static bool send_header(const cal_serve_t *s, const char *tag)
{
    uint8_t buf[CHUNK];
    uint32_t crc = CAL_BACKUP_CRC32_INIT;
    bool all_ff = true, all_00 = true;

    for (uint32_t off = 0; off < s->page_len; off += CHUNK) {
        uint32_t n = read_chunk(s, off, buf);
        crc = cal_backup_crc32_update(crc, buf, n);
        for (uint32_t i = 0; i < n; i++) {
            if (buf[i] != 0xFFu) all_ff = false;
            if (buf[i] != 0x00u) all_00 = false;
        }
    }

    char uid[2u * CAL_SERVE_UID_LEN + 1u];
    for (uint32_t i = 0; i < CAL_SERVE_UID_LEN; i++)
        snprintf(&uid[2u * i], 3, "%02X", s->uid[i]);

    char line[128];
    snprintf(line, sizeof(line), "%s v1 addr=%08lX len=%lu crc32=%08lX uid=%s state=%s\r\n",
             tag, (unsigned long)s->page_addr, (unsigned long)s->page_len,
             (unsigned long)cal_backup_crc32_final(crc), uid,
             all_ff ? "blank" : all_00 ? "zeroed" : "programmed");
    return send_str(s, line);
}

static void send_dump(cal_serve_t *s)
{
    uint8_t buf[CHUNK];

    if (!send_header(s, "CALDUMP")) return;
    for (uint32_t off = 0; off < s->page_len; off += CHUNK) {
        uint32_t n = read_chunk(s, off, buf);
        if (!s->write(buf, n)) return;
    }
    /* The trailer is a short packet, so a host driver that waits for one
     * (4096 is a multiple of 64) hands the page over at once. */
    if (send_str(s, "\r\nCALDUMP END\r\n")) s->dumps_sent++;
}

static void run_line(cal_serve_t *s)
{
    /* A terminal left in echo mode sends our own ERR lines back; answering
     * them would loop. */
    if (strncmp(s->line, "ERR", 3) == 0) return;

    if (s->line_overflow) {
        send_str(s, "ERR line too long\r\n");
    } else if (strcmp(s->line, "cal info") == 0) {
        send_header(s, "CALINFO");
    } else if (strcmp(s->line, "cal dump") == 0) {
        send_dump(s);
    } else {
        send_str(s, "ERR this is the OpenScope backup image: cal info | cal dump\r\n");
    }
}

void cal_serve_feed(cal_serve_t *s, const uint8_t *data, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++) {
        char c = (char)data[i];
        if (c == '\r' || c == '\n') {
            if (s->line_len > 0u || s->line_overflow) {
                s->line[s->line_len] = '\0';
                run_line(s);
            }
            s->line_len = 0;
            s->line_overflow = false;
        } else if (s->line_len < CAL_SERVE_LINE_MAX - 1u) {
            s->line[s->line_len++] = c;
        } else {
            s->line_overflow = true;
        }
    }
}
