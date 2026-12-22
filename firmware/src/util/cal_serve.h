/*
 * cal_serve.h - the backup image's USB commands (read-only, host-testable).
 *
 * The caldump image draws the factory calibration page on the LCD. A photo of
 * it cannot be written back; the 4096 bytes can. This answers two commands:
 *
 *   cal info   CALINFO v1 addr=08006000 len=4096 crc32=59E91404 uid=<24 hex> state=programmed
 *   cal dump   CALDUMP v1 <the same fields>, CRLF, the raw page bytes,
 *              then CRLF "CALDUMP END" CRLF
 *
 * Anything else gets one "ERR" line. There is no command that writes, and no
 * hardware access here: the page is a pointer and the output is a callback, so
 * scripts/test_cal_usb_backup.py runs this file against the real host script.
 *
 * crc32 is computed from flash on every command. It is CRC-32/IEEE (zlib.crc32).
 * uid is the MCU's 96-bit unique ID, bytes in address order, so a saved file
 * can be matched to its unit. state is programmed, blank (0xFF) or zeroed.
 */
#ifndef CAL_SERVE_H
#define CAL_SERVE_H

#include <stdbool.h>
#include <stdint.h>

#define CAL_SERVE_UID_LEN   12u
#define CAL_SERVE_LINE_MAX  32u

/* Send len bytes; false if the host is not taking them (the reply is dropped). */
typedef bool (*cal_serve_write_fn)(const uint8_t *data, uint32_t len);

typedef struct {
    const volatile uint8_t *page;
    uint32_t page_len;
    uint32_t page_addr;
    const volatile uint8_t *uid;
    cal_serve_write_fn write;
    uint32_t dumps_sent;        /* complete `cal dump` replies handed to USB */
    uint8_t line_len;
    bool line_overflow;
    char line[CAL_SERVE_LINE_MAX];
} cal_serve_t;

void cal_serve_init(cal_serve_t *s, const volatile uint8_t *page, uint32_t page_len,
                    uint32_t page_addr, const volatile uint8_t *uid,
                    cal_serve_write_fn write);

/* Feed bytes from the host. Commands end in CR or LF; empty lines are ignored. */
void cal_serve_feed(cal_serve_t *s, const uint8_t *data, uint32_t len);

#endif /* CAL_SERVE_H */
