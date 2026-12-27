#ifndef FPGA_PAYLOAD_H
#define FPGA_PAYLOAD_H

#include <stdint.h>

typedef struct {
    const uint8_t *bytes;
    uint32_t size;
} fpga_payload_t;

extern const fpga_payload_t fpga_payload;
extern const char fpga_payload_name[];

#endif
