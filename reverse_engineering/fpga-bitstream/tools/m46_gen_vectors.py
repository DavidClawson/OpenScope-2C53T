#!/usr/bin/env python3
"""M46/S2: convert work/stock/m28_trace.log -> tb/m28_vectors.hex for the RTL
replay testbench. One 32-bit word per trace row: {18'b0, si, csn, st[13:0]}
where st is the captured 14-bit state in STATE_BITS order (MSB first).

The trace log remains the canonical artifact; this is a lossless projection.
Usage: tools/oss-cad-suite/py3bin/python3.11 tools/m46_gen_vectors.py
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
LOG = os.path.join(HERE, "..", "work", "stock", "m28_trace.log")
OUT = os.path.join(HERE, "..", "tb", "m28_vectors.hex")


def main():
    rows = []
    with open(LOG) as f:
        header = f.readline()
        assert header.split()[0] == "t", f"unexpected header: {header!r}"
        for line in f:
            p = line.split()
            if len(p) < 6 or not p[0][:1].isdigit():
                continue
            t, si, csn, _c9, _c17, st = p[:6]
            assert len(st) == 14 and set(st) <= {"0", "1"}, f"bad st: {st!r}"
            word = (int(si) << 15) | (int(csn) << 14) | int(st, 2)
            rows.append(word)
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w") as f:
        f.write(f"// generated from {os.path.relpath(LOG, HERE)} — do not edit\n")
        f.write(f"// {len(rows)} rows; word = {{18'b0, si, csn, st[13:0]}}\n")
        for w in rows:
            f.write(f"{w:08x}\n")
        f.write("ffffffff\n")   # end-of-vectors sentinel for the TB
    print(f"wrote {OUT}: {len(rows)} rows + sentinel")
    return 0


if __name__ == "__main__":
    sys.exit(main())
