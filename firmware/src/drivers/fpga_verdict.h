/*
 * fpga_verdict: one sentence on whether an FPGA load took, from the readings
 * around it. Shared by `status` (the boot load) and `fpga configbb` (a load
 * from the shell), so the two cannot disagree on the same readings.
 *
 * STATUS (0x41) means nothing on its own: on a closed config port it reads
 * whatever the bus floats to (e.g. F07073FC, EXP-107, 2026-12-29, where
 * `configbb` printed "CONFIG TOOK" over a running design that never saw the
 * load). So the verdict is built from IDCODE (0x11, answer 0x0120681B):
 *   before the load: silent  => the port was already closed; nothing reached
 *                               the FPGA, and STATUS is not a reading at all.
 *   after the close: silent  => the port closed (a configured part stops
 *                               answering, Exp L), or the bus is dead.
 *                    answers => the port is still open; DONE_FINAL decides.
 * Pure logic: tests/test_fpga_verdict.c.
 */
#ifndef FPGA_VERDICT_H
#define FPGA_VERDICT_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    FV_NOT_READ = 0,   /* no IDCODE read at this point (e.g. the faithful loader) */
    FV_SILENT,         /* read, no 0x0120681B at any bit offset */
    FV_ANSWERS,        /* read, 0x0120681B found */
} fv_idcode_t;

typedef enum {
    FV_UNKNOWN = 0,         /* no IDCODE after the upload */
    FV_PORT_WAS_CLOSED,     /* silent before the load: nothing was configured by it */
    FV_CLOSED_EARLIER,      /* silent after, nothing read before: usually an earlier boot */
    FV_CLOSED_BY_LOAD,      /* answered before, silent after, DONE_FINAL set */
    FV_CLOSED_NO_DONE,      /* answered before, silent after, no DONE_FINAL */
    FV_CONFIGURED_OPEN,     /* answers after, DONE_FINAL set */
    FV_NOT_CONFIGURED,      /* answers after, no DONE_FINAL */
} fv_t;

fv_t fpga_config_verdict(fv_idcode_t before, uint32_t status, fv_idcode_t after);

/* One line for the shell; for FV_UNKNOWN .. FV_NOT_CONFIGURED. */
const char *fpga_config_verdict_text(fv_t v);

/* The load configured the FPGA (by this upload, by the readings). */
static inline bool fpga_config_verdict_took(fv_t v)
{
    return v == FV_CLOSED_BY_LOAD || v == FV_CONFIGURED_OPEN;
}

#endif
