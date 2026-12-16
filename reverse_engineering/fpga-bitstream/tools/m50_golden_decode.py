#!/usr/bin/env python3
"""M50/S3: decode a gate-level BSRAM capture into a canonical sample stream.

The stock netlist's raw ADA assembly scrambles what looks like slot order
(bit-ordering convention inside the 14-bit concat) and carries an unresolved
per-lane bit0 ([H] M7 residual: parity? marker? TB timing artifact?). This
tool applies the DOCUMENTED best-known decode rule and emits plain byte
streams that RTL testbenches can $readmemh-compare against, plus a verbatim
continuity score so the decode quality travels with the data.

Decode rule (from m_capture.py check() geometry search, revalidated 2026-12-10
against the reproduced Aug-14 dumps — see work/golden_v1/manifest.json):
  * slot order   : addresses ascending
  * lane A first : word[17:10]  (high byte of upper 9-bit lane)
  * lane B second: word[8:1]    (high byte of lower 9-bit lane)
  * lane bit0    : DROPPED (unresolved semantics; dropping it maximizes ramp
                   continuity: 55.8% vs ~0% keeping it in either position)
  * stride       : 16 raw units between consecutive slots, with a handful of
                   gap transitions logged (15 observed; wrap-point candidates)

Residual honesty: only ~55.8% of consecutive extracted bytes satisfy
next==prev+1 (mod 256); breaks coincide with the address-gap transitions.
Until bit0 semantics + gap structure are decoded, treat the stream as
STRUCTURAL reference (slot count, per-slot pairing, break positions), not
as bit-exact sample truth.

Usage:
  python3 tools/m50_golden_decode.py <bsramN.hex> [--out-prefix P]
Emits <prefix>_stream_a.hex / _stream_b.hex (one byte per line) and prints
the self-score. Exit 0 on success.
"""
import argparse
import os
import sys


def load_hex(path):
    vals = []
    for line in open(path):
        line = line.split("//")[0].strip()
        if not line or line.startswith("@"):
            continue
        try:
            vals.append(int(line, 16))
        except ValueError:
            vals.append(None)          # xxx entries -> unwritten
    return vals


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dump", help="bsram{N}.hex from m_capture run")
    ap.add_argument("--out-prefix", default=None)
    ap.add_argument("--mask", default="",
                    help="comma-separated bit indices known-floating "
                         "(e.g. 7,16 for M52-verified CH2 dead lanes); "
                         "slices overlapping them are skipped in scoring")
    ap.add_argument("--mode", default="strict", choices=["strict", "dup"],
                    help="strict: next==prev+1 (left ramp); "
                         "dup: next in {prev, prev+1} mod 128 (right ramp "
                         "(i>>1)&0x7F holds each value for 2 samples)")
    args = ap.parse_args()
    mask = [int(b) for b in args.mask.split(",") if b.strip() != ""]

    # Tolerant parse: x/z bits read as 0 but RECORDED per word — a CH2 dump
    # full of z-words must not exit early ("no nonzero words" was the M51
    # loader lie in new clothes). Written slots include contaminated ones.
    vals, contams = [], []
    for line in open(args.dump):
        line = line.split("//")[0].strip()
        if not line or line.startswith("@"):
            continue
        v = cm = 0
        for pos, c in enumerate(reversed(line)):
            try:
                v |= int(c, 16) << (4 * pos)      # hex CHAR = 4 bits!
            except ValueError:
                cm |= 0xF << (4 * pos)     # whole nibble suspect (display limit)
        vals.append(v)
        contams.append(cm)
    written = [a for a in range(len(vals)) if vals[a] or contams[a]]
    if not written:
        sys.exit(f"{args.dump}: no written words — nothing captured?")
    union_c = 0
    for a in written:
        union_c |= contams[a]
    emp_float = sorted(b for b in range(18) if (union_c >> b) & 1)
    eff_mask = sorted(set(mask) | set(emp_float))
    print(f"written slots={len(written)}  empirically-floating bits="
          f"{emp_float or 'none'}  effective mask={eff_mask}")

    addrs = written                      # file order == ascending address
    words = {a: vals[a] for a in written}
    stride = min((b - a for a, b in zip(addrs, addrs[1:])), default=0)
    gaps = [(a, b) for a, b in zip(addrs, addrs[1:]) if b - a != stride]

    def stream(shA, shB):
        a_bytes, b_bytes = [], []
        for a in addrs:                 # addr-asc order
            v = words[a]
            a_bytes.append((v >> shA) & 0xFF)
            b_bytes.append((v >> shB) & 0xFF)
        return a_bytes, b_bytes

    # ---- geometry search (mask-aware) ----------------------------------
    # Slice = word[s+7:s]; skipped if it overlaps ANY masked or empirically
    # contaminated bit. Score per mode on the interleaved (laneA,laneB)
    # sequence: 'strict' = left ramp next==prev+1 (mod 256); 'dup' = right
    # ramp (i>>1)&0x7F holds each value for two samples -> next in
    # {prev, prev+1} (mod 128).
    MOD = 128 if args.mode == "dup" else 256

    def ok(x, y):
        return (y == (x + 1) % MOD if args.mode == "strict"
                else (y == x or y == (x + 1) % MOD))

    results = []
    for sA in range(0, 11):
        for sB in range(0, 11):
            if sA == sB:
                continue
            if any(s <= b < s + 8 for s in (sA, sB) for b in eff_mask):
                continue                  # slice touches a floating lane
            seq = []
            for a in addrs:
                v = words[a]
                seq += [(v >> sA) & 0xFF, (v >> sB) & 0xFF]
            good = sum(1 for x, y in zip(seq, seq[1:]) if ok(x, y))
            results.append((good / (len(seq) - 1), sA, sB))
    results.sort(reverse=True)
    print("geometry scores:")
    for score, sAx, sBx in results[:5]:
        tag = " <- applied" if (score, sAx, sBx) == results[0] else ""
        print(f"    {100*score:5.1f}%  laneA=word[{sAx+7}:{sAx}] "
              f"laneB=word[{sBx+7}:{sBx}]{tag}")
    if not results:
        sys.exit("no uncontaminated (sA,sB) pair under mask — widen or unmask")
    _, bA, bB = results[0]
    seqA, seqB = stream(bA, bB)

    prefix = args.out_prefix or os.path.splitext(os.path.basename(args.dump))[0]
    here = os.path.dirname(os.path.abspath(__file__))
    outdir = os.path.join(here, "..", "work", "golden_v1")
    os.makedirs(outdir, exist_ok=True)
    for name, data in ((f"{prefix}_stream_a.hex", seqA), (f"{prefix}_stream_b.hex", seqB)):
        p = os.path.join(outdir, name)
        with open(p, "w") as f:
            f.write("\n".join(f"{b:02x}" for b in data) + "\n")
        print(f"wrote {p} ({len(data)} bytes)")

    print(f"slots={len(written)} range=[{addrs[0]}..{addrs[-1]}] stride={stride} "
          f"gap-transitions={len(gaps)}")
    print(f"applied geometry: laneA=word[{bA+7}:{bA}] laneB=word[{bB+7}:{bB}] "
          f"score={100*results[0][0]:.1f}% mode={args.mode} mask={eff_mask or 'none'}")
    print("NOTE: unknown bits read as 0 + excluded from scoring; bit0 semantics "
          "+ gap causes remain OPEN.")


if __name__ == "__main__":
    main()