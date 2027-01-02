#ifndef FPGA_PAYLOAD_H
#define FPGA_PAYLOAD_H

#include <stdint.h>
#include <stdbool.h>

typedef struct {
    const uint8_t *bytes;
    uint32_t size;
} fpga_payload_t;

#ifdef FPGA_SWITCH_BENCH
const fpga_payload_t *fpga_design_payload(void);
const char *fpga_design_name(void);
#define fpga_payload (*fpga_design_payload())
#define fpga_payload_name fpga_design_name()
#else
extern const fpga_payload_t fpga_payload;
extern const char fpga_payload_name[];
#endif

/* One reader per transfer. The caller owns SPI3 until the last byte.
 * Consume each page before requesting the next one. */
typedef struct {
    const uint8_t *cursor;
    unsigned remaining;
} fpga_reader_t;

#ifdef FPGA_PAYLOAD_LZ4
bool fpga_reader_open(fpga_reader_t *reader);
const uint8_t *fpga_reader_next(fpga_reader_t *reader, unsigned *length);
#else
static inline bool fpga_reader_open(fpga_reader_t *reader)
{
    reader->cursor = fpga_payload.bytes;
    reader->remaining = fpga_payload.size;
    return true;
}

static inline const uint8_t *fpga_reader_next(fpga_reader_t *reader, unsigned *length)
{
    *length = reader->remaining;
    reader->remaining = 0;
    return reader->cursor;
}
#endif

#endif
