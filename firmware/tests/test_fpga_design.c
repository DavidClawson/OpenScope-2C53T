#include "fpga_design.h"
#include <assert.h>

int main(void)
{
    volatile uint32_t req[2] = {0};
    for (unsigned flags = 0; flags < 64; ++flags) {
        uint32_t reset = flags << 26;
        bool clean = reset == POWER_RSTF_SW || reset == (POWER_RSTF_SW | POWER_RSTF_NRST);
        for (unsigned id = 1; id <= 2; ++id) {
            assert(design_post(req, id));
            assert(design_consume(req, reset) == (clean ? id : 0));
            assert(!req[0] && !req[1]);
            assert(!design_consume(req, POWER_RSTF_SW));
        }
    }
    for (unsigned i = 0; i < 64; ++i) {
        design_post(req, DESIGN_PATTERN);
        req[i / 32] ^= 1u << (i % 32);
        assert(!design_consume(req, POWER_RSTF_SW));
    }
    assert(!design_post(req, 0) && !design_post(req, 3));
    req[0] = DESIGN_TAG | 3;
    req[1] = ~req[0];
    assert(!design_consume(req, POWER_RSTF_SW));

    for (unsigned id = 1; id <= 2; ++id) {
        assert(design_byte(id, 1, 0xc3) && design_byte(id, 2, 0x0e));
        assert(design_byte(id, 3, 0xa5) && design_byte(id, 30, id));
        assert(design_byte(id, 31, 1));
        assert(!design_byte(id, 30, 3-id) && !design_byte(id, 31, 2));
        for (unsigned i = 64; i < 576; ++i) {
            uint8_t expected = id == 1 ? 128 : (i % 256) ^ (i / 256);
            assert(design_byte(id, i, expected));
            for (unsigned b = 0; b < 8; ++b)
                assert(!design_byte(id, i, expected ^ (1u << b)));
        }
    }
}
