/*
 * fpga_config_verdict(): did an FPGA load take, from IDCODE before, STATUS,
 * and IDCODE after.
 *
 * [1] every combination of the three readings, against the rule in
 *     fpga_verdict.h.
 * [2] EXP-107 (unit #1, 2026-12-29): `configbb` over a running design. IDCODE
 *     silent before and after, STATUS F07073FC (DONE_FINAL bit set by chance).
 *     It must NOT count as a load that took. Negative control: the old rule
 *     (STATUS bit 13 alone) calls it a success.
 * [3] the boot path's readings (no IDCODE before): `status` must print exactly
 *     the four lines it printed before this file existed, because scripts read
 *     them.
 * [4] the real cold load from the same day (STATUS 0003F460, IDCODE answering
 *     before and after) counts as taken.
 */
#include <stdio.h>
#include <string.h>
#include "fpga_verdict.h"

static int fails = 0;
#define CHECK(cond, ...) do { if (cond) { printf("  PASS: "); } else { printf("  FAIL: "); fails++; } \
                              printf(__VA_ARGS__); printf("\n"); } while (0)

#define DONE    0x0003F460u   /* cold load, unit #1: DONE_FINAL set */
#define NODONE  0x00039020u   /* the old refusal signature: DONE_FINAL clear */
#define CLOSED  0xF07073FCu   /* STATUS read on a closed port (EXP-107) */

int main(void)
{
    printf("[1] the rule\n");
    {
        const fv_idcode_t b[] = { FV_NOT_READ, FV_SILENT, FV_ANSWERS };
        const char *bn[] = { "not read", "silent", "answers" };
        const uint32_t st[] = { DONE, NODONE, 0xFFFFFFFFu };
        int n = 0, ok = 0;
        for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) for (int k = 0; k < 3; k++) {
            fv_t v = fpga_config_verdict(b[i], st[j], b[k]);
            const int done = st[j] == DONE;
            fv_t want =
                b[i] == FV_SILENT   ? FV_PORT_WAS_CLOSED :
                b[k] == FV_NOT_READ ? FV_UNKNOWN :
                b[k] == FV_SILENT   ? (b[i] == FV_NOT_READ ? FV_CLOSED_EARLIER
                                       : done ? FV_CLOSED_BY_LOAD : FV_CLOSED_NO_DONE) :
                done ? FV_CONFIGURED_OPEN : FV_NOT_CONFIGURED;
            n++; ok += v == want;
            if (v != want) printf("    before %s, STATUS %08X, after %s: got %d, want %d\n",
                                  bn[i], (unsigned)st[j], bn[k], v, want);
        }
        CHECK(ok == n, "%d of %d combinations", ok, n);
        CHECK(!fpga_config_verdict_took(fpga_config_verdict(FV_ANSWERS, 0xFFFFFFFFu, FV_ANSWERS)),
              "STATUS FFFFFFFF (bit 13 set, MISO floating high) is not DONE_FINAL");
        int took = 0;
        for (int i = 0; i < 3; i++) for (int k = 0; k < 3; k++)
            took += fpga_config_verdict_took(fpga_config_verdict(FV_SILENT, DONE, b[k]));
        CHECK(took == 0, "silent before the load: never 'took', whatever STATUS and after say");
    }

    printf("[2] EXP-107: configbb over a running design\n");
    {
        fv_t v = fpga_config_verdict(FV_SILENT, CLOSED, FV_SILENT);
        CHECK(!fpga_config_verdict_took(v), "verdict: %s", fpga_config_verdict_text(v));
        CHECK(((CLOSED >> 13) & 1u) == 1u,
              "negative control: the old rule (STATUS bit 13 alone) called it a success");
    }

    printf("[3] status (boot load, no IDCODE before): the same four lines as before\n");
    {
        CHECK(!strcmp(fpga_config_verdict_text(fpga_config_verdict(FV_NOT_READ, DONE, FV_NOT_READ)),
                      "unknown (no IDCODE read after the upload)"), "IDCODE after not read");
        CHECK(!strcmp(fpga_config_verdict_text(fpga_config_verdict(FV_NOT_READ, 0, FV_SILENT)),
                      "port closed: configured, usually from an earlier boot (a dead bus reads the same)"),
              "IDCODE after silent");
        CHECK(!strcmp(fpga_config_verdict_text(fpga_config_verdict(FV_NOT_READ, DONE, FV_ANSWERS)),
                      "configured by this upload (DONE_FINAL set, port still answers)"),
              "IDCODE after answers, DONE_FINAL");
        CHECK(!strcmp(fpga_config_verdict_text(fpga_config_verdict(FV_NOT_READ, NODONE, FV_ANSWERS)),
                      "NOT configured (port still answers, no DONE_FINAL)"),
              "IDCODE after answers, no DONE_FINAL");
    }

    printf("[4] the cold load on unit #1, 2026-12-29\n");
    {
        fv_t v = fpga_config_verdict(FV_ANSWERS, DONE, FV_ANSWERS);
        CHECK(fpga_config_verdict_took(v), "verdict: %s", fpga_config_verdict_text(v));
    }

    printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
