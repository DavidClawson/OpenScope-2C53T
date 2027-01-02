#include "fpga_payload.h"
#include "fpga_blocks.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc,char **argv)
{
    assert(argc==4);
    static uint8_t input[130000],page[WIRE_PAGE];
    FILE *f=fopen(argv[1],"rb");
    assert(f);
    unsigned n=fread(input,1,sizeof input,f);
    fclose(f);
    unsigned role=atoi(argv[2]);
    assert(wire_check(input,n,role,page));
    assert(!wire_check(input,n,3-role,page));
    for (unsigned i=0;i<HEADER_BYTES;i++) {
        input[i]^=1;
        assert(!wire_check(input,n,role,page));
        input[i]^=1;
    }
    assert(!wire_check(input,n-1,role,page));
    for (unsigned i=HEADER_BYTES;i<n;i+=997) {
        input[i]^=0x40;
        assert(!wire_check(input,n,role,page));
        input[i]^=0x40;
    }
    f=fopen(argv[3],"wb");
    assert(f);
    for (unsigned pass = 0; pass < 2; ++pass) {
        fpga_reader_t reader;
        assert(fpga_reader_open(&reader));
        assert(reader.remaining == WIRE_BYTES);
        rewind(f);
        while (reader.remaining) {
            unsigned length;
            const uint8_t *data = fpga_reader_next(&reader, &length);
            assert(length > 0 && length <= WIRE_PAGE);
            assert(fwrite(data, 1, length, f) == length);
        }
        assert(ftell(f) == WIRE_BYTES);
    }
    fclose(f);
}
