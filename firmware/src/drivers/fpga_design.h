#pragma once
#include "power.h"
#include <stdbool.h>
#include <stdint.h>

/* EXP-107 bench guest only. A request is valid for one software reset.
 * Use a distinct tag from both the power request and the streaming fork. */
enum { DESIGN_SCOPE = 1, DESIGN_PATTERN = 2, DESIGN_VERSION = 1 };
#define DESIGN_TAG 0x46504700u

static inline bool design_valid(unsigned id)
{
    return id == DESIGN_SCOPE || id == DESIGN_PATTERN;
}

static inline bool design_post(volatile uint32_t req[2], unsigned id)
{
    if (!design_valid(id)) return false;
    req[1] = ~(DESIGN_TAG | id);
    req[0] = DESIGN_TAG | id;
    return true;
}

/* Return zero for an ordinary boot. NRST may accompany SW. */
static inline unsigned design_consume(volatile uint32_t req[2], uint32_t flags)
{
    uint32_t tag = req[0], inverse = req[1];
    req[0] = req[1] = 0;
    uint32_t mask = POWER_RSTF_SW | POWER_RSTF_POR | POWER_RSTF_WDT |
                    POWER_RSTF_WWDT | POWER_RSTF_LP;
    unsigned id = tag & 255;
    if ((flags & mask) != POWER_RSTF_SW || tag != ~inverse ||
        (tag & ~255u) != DESIGN_TAG || !design_valid(id)) return 0;
    return id;
}

/* Byte positions include the opcode. 0E[0..29] keeps its existing meaning. */
static inline bool design_byte(unsigned id, unsigned i, uint8_t value)
{
    switch (i) {
    case 1: return value == 0xc3;
    case 2: return value == 0x0e;
    case 3: return value == 0xa5;
    case 30: return value == id;
    case 31: return value == DESIGN_VERSION;
    default:
        if (i < 64) return true;
        return value == (id == DESIGN_PATTERN ? (uint8_t)(i ^ (i >> 8)) : 0x80);
    }
}

void fpga_design_boot(uint32_t flags);
unsigned fpga_design_id(void);
bool fpga_design_requested(void);
bool fpga_design_check(void);
void fpga_design_post(unsigned id);
void fpga_design_reset(unsigned id);
