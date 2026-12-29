/*
 * Host unit test for mcu_cal.c against archived factory calibration pages
 * and synthetic corrupt-entry cases.
 */

#include "mcu_cal.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void load_page(const char *path, uint8_t buf[4096])
{
    FILE *f = fopen(path, "rb");
    assert(f != NULL);
    size_t n = fread(buf, 1, 4096, f);
    fclose(f);
    assert(n == 4096);
}

static void write_u16_le(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)(v >> 8);
}

static void set_entry(uint8_t page[4096], uint8_t ch, uint8_t bank,
                      uint8_t range, uint16_t base, uint16_t upper)
{
    uint32_t idx = (uint32_t)bank * MCU_CAL_RANGES + range;
    uint32_t off_b = MCU_CAL_OFF + 4u * idx + ((ch == 2u) ? 2u : 0u);
    uint32_t off_u = MCU_CAL_OFF + 4u * (30u + idx) + ((ch == 2u) ? 2u : 0u);
    write_u16_le(page + off_b, base);
    write_u16_le(page + off_u, upper);
}

static void check_all_clean(const uint8_t page[4096])
{
    assert(mcu_cal_status_from(page) == MCU_CAL_OK);
    for (uint8_t ch = 1; ch <= 2; ch++) {
        for (uint8_t bk = 0; bk < MCU_CAL_BANKS; bk++) {
            for (uint8_t r = 0; r < MCU_CAL_RANGES; r++) {
                uint16_t b = 0, u = 0;
                assert(mcu_cal_offset_pair_from(page, ch, bk, r, &b, &u));
                assert(b >= 1 && b <= MCU_CAL_CODE_MAX);
                assert(u > b && u <= MCU_CAL_CODE_MAX);
            }
        }
    }
}

int main(void)
{
    uint8_t page[4096];

    /* 1. Archived clean pages: unit #1 and unit #3. */
    load_page("../archive/factory_cal/unit1_mcu_settings_page_0x08006000.bin", page);
    check_all_clean(page);

    load_page("../archive/factory_cal/unit3_pristine_mcu_settings_page_0x08006000.bin", page);
    check_all_clean(page);

    /* 2. Archived page with bad CH1 bank-0 r0 (base=58911 > 4095). */
    load_page("../archive/factory_cal/unlabelled_rev_saulvalenzuela23_mcu_settings_page_0x08006000.bin", page);
    assert(mcu_cal_status_from(page) == MCU_CAL_OK);
    {
        uint16_t b = 123u, u = 456u;
        assert(!mcu_cal_offset_pair_from(page, 1u, 0u, 0u, &b, &u));
        assert(b == 123u && u == 456u); /* untouched on failure */
        /* Banks 1 and 2 on CH1 r0 remain valid. */
        assert(mcu_cal_offset_pair_from(page, 1u, 1u, 0u, &b, &u));
        assert(mcu_cal_offset_pair_from(page, 1u, 2u, 0u, &b, &u));
        /* All other 29 CH1 pairs and all 30 CH2 pairs pass. */
        for (uint8_t bk = 0; bk < MCU_CAL_BANKS; bk++) {
            for (uint8_t r = 0; r < MCU_CAL_RANGES; r++) {
                if (!(bk == 0u && r == 0u))
                    assert(mcu_cal_offset_pair_from(page, 1u, bk, r, &b, &u));
                assert(mcu_cal_offset_pair_from(page, 2u, bk, r, &b, &u));
            }
        }
    }

    /* 3. Signature 0xAA accepted ("settings reset, calibration kept"); 0xFF rejected. */
    load_page("../archive/factory_cal/unit1_mcu_settings_page_0x08006000.bin", page);
    page[0] = MCU_CAL_SIG_RESET;
    assert(mcu_cal_status_from(page) == MCU_CAL_OK);
    page[0] = 0xFFu;
    assert(mcu_cal_status_from(page) == MCU_CAL_NO_PAGE);
    page[0] = MCU_CAL_SIG;

    /* 4. Sentinel 0x0000 and 0xFFFF rejected. */
    write_u16_le(page + MCU_CAL_OFF + 4u * 59u + 2u, 0x0000u);
    assert(mcu_cal_status_from(page) == MCU_CAL_NO_TABLE);
    write_u16_le(page + MCU_CAL_OFF + 4u * 59u + 2u, 0xFFFFu);
    assert(mcu_cal_status_from(page) == MCU_CAL_NO_TABLE);

    /* 5. Synthetic corrupt entries on top of clean unit #1 page. */
    load_page("../archive/factory_cal/unit1_mcu_settings_page_0x08006000.bin", page);
    {
        uint16_t b = 0, u = 0;

        /* Unit #2 style >12-bit upper (0xDC5B). */
        set_entry(page, 1u, 0u, 0u, 1690u, 0xDC5Bu);
        assert(!mcu_cal_offset_pair_from(page, 1u, 0u, 0u, &b, &u));

        /* Inverted/out-of-range pair (62808, 7373). */
        set_entry(page, 1u, 0u, 1u, 62808u, 7373u);
        assert(!mcu_cal_offset_pair_from(page, 1u, 0u, 1u, &b, &u));

        /* Valid 12-bit values but bad span (900). */
        set_entry(page, 1u, 0u, 2u, 1600u, 2500u);
        assert(!mcu_cal_offset_pair_from(page, 1u, 0u, 2u, &b, &u));

        /* Normal span (1590) but shifted +80 codes from banks 1 & 2 (cross-bank outlier). */
        assert(mcu_cal_offset_pair_from(page, 2u, 1u, 3u, &b, &u));
        set_entry(page, 2u, 0u, 3u, (uint16_t)(b + 80u), (uint16_t)(u + 80u));
        assert(!mcu_cal_offset_pair_from(page, 2u, 0u, 3u, &b, &u));
        /* Banks 1 and 2 on the same (ch, range) still pass. */
        assert(mcu_cal_offset_pair_from(page, 2u, 1u, 3u, &b, &u));
        assert(mcu_cal_offset_pair_from(page, 2u, 2u, 3u, &b, &u));

        /* Parameter domain checks. */
        assert(!mcu_cal_offset_pair_from(page, 0u, 0u, 0u, &b, &u));
        assert(!mcu_cal_offset_pair_from(page, 3u, 0u, 0u, &b, &u));
        assert(!mcu_cal_offset_pair_from(page, 1u, 3u, 0u, &b, &u));
        assert(!mcu_cal_offset_pair_from(page, 1u, 0u, 10u, &b, &u));
        assert(!mcu_cal_offset_pair_from(page, 1u, 0u, 0u, NULL, &u));
        assert(!mcu_cal_offset_pair_from(page, 1u, 0u, 0u, &b, NULL));
    }

    printf("test_mcu_cal: ALL PASS\n");
    return 0;
}
