/* Compare every byte from the actual two-image firmware reader with the
 * independently generated, uncompressed wire arrays. Host only. */
#include <assert.h>
#include <string.h>
#include "fpga_design.h"
#include "fpga_payload.h"

#define fpga_h2_cal_table scope_wire
#include "switch-scope.h"
static const char scope_name[] = FPGA_BITSTREAM_NAME;
#undef fpga_h2_cal_table
#undef FPGA_BITSTREAM_NAME
#undef FPGA_H2_CAL_TABLE_SIZE
#define fpga_h2_cal_table pattern_wire
#include "switch-pattern.h"

static void check(unsigned id, const char *name, const uint8_t *wire, unsigned size)
{
    fpga_reader_t r;
    assert(fpga_design_id() == id && !strcmp(fpga_payload_name, name));
    assert(fpga_payload.size == size && fpga_reader_open(&r));
    unsigned pos = 0;
    while (r.remaining) {
        unsigned n;
        const uint8_t *page = fpga_reader_next(&r, &n);
        assert(n && n <= size - pos && memcmp(page, wire + pos, n) == 0);
        pos += n;
    }
    assert(pos == size);
}

int main(void)
{
    fpga_design_boot(POWER_RSTF_POR);
    assert(!fpga_design_requested());
    check(DESIGN_SCOPE, scope_name, scope_wire, sizeof scope_wire);
    fpga_design_post(DESIGN_PATTERN);
    fpga_design_boot(POWER_RSTF_SW);
    assert(fpga_design_requested());
    check(DESIGN_PATTERN, FPGA_BITSTREAM_NAME, pattern_wire, sizeof pattern_wire);
    fpga_design_boot(POWER_RSTF_SW);
    assert(!fpga_design_requested());
    check(DESIGN_SCOPE, scope_name, scope_wire, sizeof scope_wire);
    fpga_design_post(DESIGN_SCOPE);
    fpga_design_boot(POWER_RSTF_SW);
    assert(fpga_design_requested());
    check(DESIGN_SCOPE, scope_name, scope_wire, sizeof scope_wire);
}
