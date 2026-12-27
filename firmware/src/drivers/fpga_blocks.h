#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

enum { WIRE_BYTES=115638, WIRE_PAGE=4096, HEADER_BYTES=20 };

static uint32_t wire32(const uint8_t *p)
{
    return p[0] | p[1]<<8 | p[2]<<16 | (uint32_t)p[3]<<24;
}

static bool extend(const uint8_t **p,const uint8_t *end,unsigned *n)
{
    if (*n==15) {
        unsigned b;
        do {
            if (*p==end) return false;
            b=*(*p)++;
            *n+=b;
        } while (b==255);
    }
    return true;
}

/* Independent LZ4 blocks. Offset references cannot cross a page boundary. */
static bool wire_block(const uint8_t *p,unsigned length,uint8_t *out,unsigned need)
{
    const uint8_t *end=p+length;
    unsigned pos=0;
    while (p<end) {
        unsigned token=*p++, n=token>>4;
        if (!extend(&p,end,&n) || n>need-pos || n>(unsigned)(end-p)) return false;
        memcpy(out+pos,p,n);
        pos+=n;
        p+=n;
        if (p==end) return pos==need;
        if (end-p<2) return false;
        unsigned back=p[0] | p[1]<<8;
        p+=2;
        n=token&15;
        if (!back || back>pos || !extend(&p,end,&n) || n+4>need-pos) return false;
        for (n+=4;n;n--,pos++) out[pos]=out[pos-back];
    }
    return false;
}

static bool wire_check(const uint8_t *p,unsigned size,unsigned role,uint8_t *scratch)
{
    if (size<HEADER_BYTES || memcmp(p,"FPG1",4) || wire32(p+4)!=role ||
        wire32(p+8)!=size-HEADER_BYTES || wire32(p+12)!=WIRE_BYTES) return false;
    const uint8_t *end=p+size;
    uint32_t expected=wire32(p+16), crc=~0u;
    p+=HEADER_BYTES;
    for (unsigned i=0;i<WIRE_BYTES;i+=WIRE_PAGE) {
        unsigned need=WIRE_BYTES-i<WIRE_PAGE ? WIRE_BYTES-i : WIRE_PAGE;
        if (end-p<2) return false;
        unsigned n=p[0] | p[1]<<8;
        p+=2;
        if (n>(unsigned)(end-p) || !wire_block(p,n,scratch,need)) return false;
        p+=n;
        for (unsigned j=0;j<need;j++) {
            crc^=scratch[j];
            for (unsigned k=0;k<8;k++) crc=(crc>>1)^((0u-(crc&1u))&0xedb88320u);
        }
    }
    return p==end && ~crc==expected;
}
