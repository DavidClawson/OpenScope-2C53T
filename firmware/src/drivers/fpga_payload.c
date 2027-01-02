#include "fpga_payload.h"
#ifdef FPGA_PAYLOAD_LZ4
#include "fpga_blocks.h"
#include "packed_fpga.h"

static uint8_t page[WIRE_PAGE];
#ifdef FPGA_SWITCH_BENCH
#include "fpga_design.h"

static volatile uint32_t request[2] __attribute__((section(".noinit")));
static unsigned requested;
static const struct {
    fpga_payload_t payload;
    unsigned stored;
    const char *name;
} designs[] = {
    [DESIGN_SCOPE] = {{packed_wire, WIRE_BYTES}, sizeof packed_wire, FPGA_BITSTREAM_NAME},
    [DESIGN_PATTERN] = {{packed_pattern, WIRE_BYTES}, sizeof packed_pattern, FPGA_PATTERN_NAME}
};

void fpga_design_boot(uint32_t flags)
{
    requested = design_consume(request, flags);
}

bool fpga_design_requested(void) { return requested != 0; }
unsigned fpga_design_id(void) { return requested ? requested : DESIGN_SCOPE; }
const fpga_payload_t *fpga_design_payload(void) { return &designs[fpga_design_id()].payload; }
const char *fpga_design_name(void) { return designs[fpga_design_id()].name; }

void fpga_design_post(unsigned id) { design_post(request, id); }
#else
const char fpga_payload_name[] = FPGA_BITSTREAM_NAME;
const fpga_payload_t fpga_payload = { packed_wire, WIRE_BYTES };
#endif

bool fpga_reader_open(fpga_reader_t *reader)
{
    /* Validate framing, all block boundaries and wire CRC before touching CS. */
#ifdef FPGA_SWITCH_BENCH
    unsigned id = fpga_design_id();
    if (!wire_check(fpga_payload.bytes, designs[id].stored, id, page))
        return false;
#else
    if (!wire_check(packed_wire, sizeof packed_wire, 1, page))
        return false;
#endif
    reader->cursor = fpga_payload.bytes + HEADER_BYTES;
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
