#include "fpga_payload.h"
#ifdef FPGA_PAYLOAD_LZ4
#include "fpga_blocks.h"
#include "packed_fpga.h"

static uint8_t page[WIRE_PAGE];
const char fpga_payload_name[] = FPGA_BITSTREAM_NAME;
const fpga_payload_t fpga_payload = { packed_wire, WIRE_BYTES };

bool fpga_reader_open(fpga_reader_t *reader)
{
    /* Validate framing, all block boundaries and wire CRC before touching CS. */
    if (!wire_check(packed_wire, sizeof packed_wire, 1, page))
        return false;
    reader->cursor = packed_wire + HEADER_BYTES;
    reader->remaining = WIRE_BYTES;
    return true;
}

const uint8_t *fpga_reader_next(fpga_reader_t *reader, unsigned *length)
{
    /* The complete stream was preflighted in immutable internal flash. */
    const uint8_t *p = reader->cursor;
    unsigned stored = p[0] | p[1] << 8;
    *length = reader->remaining < WIRE_PAGE ? reader->remaining : WIRE_PAGE;
    (void)wire_block(p + 2, stored, page, *length);
    reader->remaining -= *length;
    reader->cursor += 2 + stored;
    return page;
}
#else
#include "fpga_cal_table.h"

/* The stock SPI3 capture (issue #18, window 4) defines the byte order
 * following 0x3B. The alternate .fs header uses the same wire order.
 * Keep one immutable array in flash. Each uploader owns its CS framing
 * and cursor. A version-only reference must not retain the array. */
_Static_assert(sizeof fpga_h2_cal_table == FPGA_H2_CAL_TABLE_SIZE, "H2 size");
_Static_assert(FPGA_H2_CAL_TABLE_SIZE >= 16, "diagnostic tail window");
const fpga_payload_t fpga_payload = {
    fpga_h2_cal_table, sizeof fpga_h2_cal_table
};
#ifdef FPGA_ALT_BITSTREAM
const char fpga_payload_name[] = FPGA_BITSTREAM_NAME;
#else
const char fpga_payload_name[] = "stock";
#endif
#endif
