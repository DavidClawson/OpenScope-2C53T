/*
 * The meter decoder against stock V1.2.0's own readings.
 *
 * tests/fixtures/meter_stock_frames.h holds 188 frames a retail 2C53T's meter
 * chip sent while the unit ran stock firmware, each with the reading stock had
 * for it (read from stock's RAM; the header says how and from which public
 * log). This test decodes every one and compares the text and the unit with
 * stock's.
 *
 *   STOCK_SAME: the decoder must show what stock showed. A failure here is a
 *   regression against a real frame.
 *
 *   The others are frames main reads differently today. For those the
 *   decoder may still give what main gives now, or what stock showed (the
 *   test then says which entries to move to STOCK_SAME); anything else fails,
 *   so a change cannot turn "no reading" into a number stock never showed
 *   without someone looking.
 *
 * It is a comparison with one unit's stock firmware, not with a reference
 * meter: it says nothing about which of two differing readings is right.
 *
 * Build:
 *   make -C firmware test-meter-stock-corpus
 */

#include <stdio.h>
#include <string.h>

#include "meter_data.h"
#include "fixtures/meter_stock_frames.h"

/* What each known difference is, as main at e5fdee0 behaves. */
static const char *const DIFF_NAME[STOCK_DIFF_KINDS] = {
    [STOCK_SAME] = "shows what stock showed",
    /* AC V, AC mA, AC A: METER_REJECT_MISSING_AC_EVIDENCE unless bytes 10 and
     * 11 hold 45 to 65. Stock shows a reading. (#86, PR #97) */
    [STOCK_DIFF_AC_EVIDENCE] = "AC: no reading unless bytes 10-11 hold 45 to 65 (#86, PR #97)",
    /* AC V with frame[2] bit 3, the leading 1 of the five-digit display:
     * METER_REJECT_UNSUPPORTED_EXTENSION. Stock shows 1.0085 V, 11.047 V.
     * (PR #97 reads these) */
    [STOCK_DIFF_ACV_LEADING_ONE] = "AC V: no reading when the display's leading 1 is lit (PR #97)",
    /* DC A: ten times stock's reading, and three decimals for stock's four. (#101, PR #111) */
    [STOCK_DIFF_DCA_LOW_RANGE] = "DC A: ten times stock's reading (#101, PR #111)",
    /* DC mA: stock shows these positive. (#101, PR #117) */
    [STOCK_DIFF_DCMA_SIGN] = "DC mA: negative where stock is positive (#101, PR #117)",
    /* Megaohms with frame[8] bit 7: the same resistance, written in kOhm with
     * four digits where stock writes MOhm with five (tests/test_meter_data.c
     * pins "973.9" kOhm for 0.9739 MOhm). */
    [STOCK_DIFF_MOHM_IN_KOHM] = "MOhm: same resistance, written in kOhm",
    /* Megaohms without frame[8] bit 7: stock showed 4.481 MOhm, main gives
     * 448.1 kOhm. One frame, with fingers across the probes. */
    [STOCK_DIFF_MOHM_TENTH] = "MOhm: a tenth of stock's reading (4.481 MOhm read as 448.1 kOhm)",
};

int main(void)
{
    const unsigned n = sizeof(STOCK_FRAMES) / sizeof(STOCK_FRAMES[0]);
    unsigned unchanged[STOCK_DIFF_KINDS] = { 0 };
    unsigned now_same[STOCK_DIFF_KINDS] = { 0 };
    unsigned failed = 0;

    printf("Meter decoder against stock V1.2.0's own readings: %u frames\n", n);

    for (unsigned i = 0; i < n; i++) {
        const stock_frame_t *f = &STOCK_FRAMES[i];
        const char *source = STOCK_FRAME_SOURCES[f->source];

        meter_data_init();
        meter_data_process_frame(f->frame, f->submode);

        int normal = meter_reading.valid && meter_reading.result_class == METER_RESULT_NORMAL;
        const char *text = normal ? meter_reading.display_str : "";
        const char *unit = (normal && meter_reading.unit_suffix) ? meter_reading.unit_suffix : "";

        int as_stock = normal && strcmp(text, f->stock_text) == 0 && strcmp(unit, f->stock_unit) == 0;
        int as_main = f->diff != STOCK_SAME &&
                      strcmp(text, f->main_text) == 0 && strcmp(unit, f->main_unit) == 0;

        if (as_stock) {
            now_same[f->diff]++;
            if (f->diff != STOCK_SAME) {
                printf("  entry %u now shows what stock showed (%s %s): move it to STOCK_SAME\n",
                       i, f->stock_text, f->stock_unit);
            }
        } else if (as_main) {
            unchanged[f->diff]++;
        } else {
            failed++;
            printf("  FAIL entry %u (submode %u, %s): stock \"%s\" %s, decoder \"%s\" %s (reject %u)",
                   i, (unsigned)f->submode, source, f->stock_text, f->stock_unit,
                   text, unit, (unsigned)meter_reading.reject_reason);
            if (f->diff != STOCK_SAME) {
                printf(", main gave \"%s\" %s", f->main_text, f->main_unit);
            }
            printf("\n");
        }
    }

    printf("  %-70s %3u\n", DIFF_NAME[STOCK_SAME], now_same[STOCK_SAME]);
    for (unsigned k = STOCK_SAME + 1; k < STOCK_DIFF_KINDS; k++) {
        printf("  %-70s %3u", DIFF_NAME[k], unchanged[k]);
        if (now_same[k]) printf("   (%u more now as stock)", now_same[k]);
        printf("\n");
    }

    if (failed) {
        printf("test_meter_stock_corpus: %u of %u FAILED\n", failed, n);
        return 1;
    }
    printf("test_meter_stock_corpus: all passed\n");
    return 0;
}
