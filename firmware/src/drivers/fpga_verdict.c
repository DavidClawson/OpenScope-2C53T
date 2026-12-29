/* fpga_verdict: see fpga_verdict.h. */
#include "fpga_verdict.h"

fv_t fpga_config_verdict(fv_idcode_t before, uint32_t status, fv_idcode_t after)
{
    /* 0xFFFFFFFF is MISO pulled high with nothing driving it, not a status. */
    const bool done = status != 0xFFFFFFFFu && ((status >> 13) & 1u) != 0;
    if (before == FV_SILENT)    return FV_PORT_WAS_CLOSED;
    if (after == FV_NOT_READ)   return FV_UNKNOWN;
    if (after == FV_SILENT) {
        if (before == FV_NOT_READ) return FV_CLOSED_EARLIER;
        return done ? FV_CLOSED_BY_LOAD : FV_CLOSED_NO_DONE;
    }
    return done ? FV_CONFIGURED_OPEN : FV_NOT_CONFIGURED;
}

const char *fpga_config_verdict_text(fv_t v)
{
    switch (v) {
    case FV_PORT_WAS_CLOSED:
        return "port closed before the load: nothing reached the FPGA, and"
               " STATUS was read on a closed port (ignore it)";
    case FV_CLOSED_EARLIER:
        return "port closed: configured, usually from an earlier boot"
               " (a dead bus reads the same)";
    case FV_CLOSED_BY_LOAD:
        return "configured by this upload (DONE_FINAL set, then the port closed)";
    case FV_CLOSED_NO_DONE:
        return "port stopped answering during the load, no DONE_FINAL: not trusted";
    case FV_CONFIGURED_OPEN:
        return "configured by this upload (DONE_FINAL set, port still answers)";
    case FV_NOT_CONFIGURED:
        return "NOT configured (port still answers, no DONE_FINAL)";
    case FV_UNKNOWN:
    default:
        return "unknown (no IDCODE read after the upload)";
    }
}
