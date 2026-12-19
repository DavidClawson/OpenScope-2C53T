#!/usr/bin/env python3
"""stockshape.py — re-emit a Gowin GW1N-2 bitstream in the exact SHAPE of the
stock FNIRSI image, so the only difference left between our image and one this
chip is known to accept is the design itself.

apicula's gowin_pack differs from stock in three header/footer details:
  1. 0x10 flags word: apicula writes its generic default `10 00 00 00 00 ae 00 00`
     (chipdb_builder.gen_hdr, labelled "flags?"); stock writes `10 00 .. 00`.
  2. Frame count: apicula emits block-RAM init frames only when the design has
     block RAM, so a RAM-less design is 466 frames; stock always carries the
     256-frame (all-zero) BSRAM init region after the 466 fabric frames = 722.
  3. 0x0A footer: apicula writes 0; stock writes the 16-bit big-endian sum of
     every frame's 152 data bytes (verified against stock: 0x2377).

CRC model (apicula bslib.write_bitstream): CRC-16/ARC per frame over
  frame 0: the header commands after the 3-entry preamble, minus the 0xD2 SPI
           address command, followed by the frame's 152 data bytes;
  frame n: six 0xFF bytes followed by the frame's 152 data bytes.
Each frame line = 152 data + 2 CRC (little-endian) + 6 x 0xFF.

Usage:
  stockshape.py --selftest STOCK.bin        # re-emit stock, demand byte-identity
  stockshape.py IN.fs OUT.fs [--frames 722] [--flags10 stock|keep] [--checksum stock|keep]
"""
import argparse
import sys

FRAME_DATA = 152
FRAME_LEN = 160
N_HDR = 10          # cmd_hdr entries (lengths 20,2,2,8,8,8,4,8,4,4 = 68 B)
HDR_LENS = [20, 2, 2, 8, 8, 8, 4, 8, 4, 4]
FTR_LENS = [20, 8, 8, 4, 8, 2]   # cmd_ftr (= 50 B)


def crc16_arc(data: bytes) -> int:
    crc = 0
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def parse_bin(b: bytes):
    hdr, off = [], 0
    for n in HDR_LENS:
        hdr.append(bytearray(b[off:off + n])); off += n
    assert hdr[2] == b'\xa5\xc3', 'no Gowin sync word'
    assert hdr[9][:2] == b'\x3b\x80', 'no 0x3B frame-count command'
    nframes = int.from_bytes(hdr[9][2:4], 'big')
    frames = []
    for _ in range(nframes):
        fr = b[off:off + FRAME_LEN]; off += FRAME_LEN
        assert fr[FRAME_DATA + 2:] == b'\xff' * 6, 'frame pad is not 6 x FF'
        frames.append(bytes(fr[:FRAME_DATA]))
    ftr = []
    for n in FTR_LENS:
        ftr.append(bytearray(b[off:off + n])); off += n
    assert off == len(b), f'trailing bytes: parsed {off} of {len(b)}'
    return hdr, frames, ftr


def parse_fs(path: str) -> bytes:
    bits = ''.join(l.strip() for l in open(path)
                   if l.strip() and not l.lstrip().startswith('//'))
    assert len(bits) % 8 == 0
    return int(bits, 2).to_bytes(len(bits) // 8, 'big')


def check_crcs(hdr, frames, raw: bytes):
    """Verify every stored frame CRC in `raw` against the model."""
    off = sum(HDR_LENS)
    crcdat = bytearray()
    for i, ba in enumerate(hdr):
        if i >= 3 and ba[0] != 0xD2:
            crcdat.extend(ba)
    bad = 0
    for n, data in enumerate(frames):
        stored = int.from_bytes(raw[off + FRAME_DATA:off + FRAME_DATA + 2], 'little')
        calc = crc16_arc(bytes(crcdat) + data)
        bad += stored != calc
        crcdat = bytearray(b'\xff' * 6)
        off += FRAME_LEN
    return bad


def emit(hdr, frames, ftr) -> bytes:
    hdr = [bytearray(h) for h in hdr]
    hdr[9][2:4] = len(frames).to_bytes(2, 'big')
    out = bytearray()
    crcdat = bytearray()
    for i, ba in enumerate(hdr):
        if i >= 3 and ba[0] != 0xD2:
            crcdat.extend(ba)
        out += ba
    for data in frames:
        crc = crc16_arc(bytes(crcdat) + data)
        out += data + crc.to_bytes(2, 'little') + b'\xff' * 6
        crcdat = bytearray(b'\xff' * 6)
    for ba in ftr:
        out += ba
    return bytes(out)


def checksum(frames) -> int:
    t = 0
    for data in frames:
        for i in range(0, FRAME_DATA, 2):
            t += (data[i] << 8) | data[i + 1]
    return t & 0xFFFF


def write_fs(path: str, b: bytes):
    """Same line layout as apicula: one line per command / frame."""
    lines, off = [], 0
    hdr_n = sum(HDR_LENS)
    for n in HDR_LENS:
        lines.append(b[off:off + n]); off += n
    while off < len(b) - sum(FTR_LENS):
        lines.append(b[off:off + FRAME_LEN]); off += FRAME_LEN
    for n in FTR_LENS:
        lines.append(b[off:off + n]); off += n
    with open(path, 'w') as f:
        for l in lines:
            f.write(''.join(f'{x:08b}' for x in l) + '\n')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('inp')
    ap.add_argument('out', nargs='?')
    ap.add_argument('--selftest', action='store_true')
    ap.add_argument('--frames', type=int, default=722)
    ap.add_argument('--flags10', choices=['stock', 'keep'], default='stock')
    ap.add_argument('--checksum', choices=['stock', 'keep'], default='stock')
    a = ap.parse_args()

    raw = open(a.inp, 'rb').read() if a.inp.endswith('.bin') else parse_fs(a.inp)
    hdr, frames, ftr = parse_bin(raw)
    bad = check_crcs(hdr, frames, raw)
    print(f'{a.inp}: {len(frames)} frames, flags10={bytes(hdr[4]).hex()}, '
          f'0x0A={bytes(ftr[1]).hex()}, CRC model mismatches={bad}')

    if a.selftest:
        again = emit(hdr, frames, ftr)
        ok_bytes = again == raw
        ok_sum = checksum(frames) == int.from_bytes(ftr[1][6:8], 'big')
        print(f'selftest: re-emit byte-identical={ok_bytes}, '
              f'checksum model={ok_sum} (0x{checksum(frames):04x})')
        sys.exit(0 if (ok_bytes and ok_sum and bad == 0) else 1)

    if bad:
        sys.exit('input CRCs do not match the model; refusing to re-emit')
    if a.frames < len(frames):
        sys.exit(f'--frames {a.frames} < {len(frames)}: would drop fabric frames')
    if any(len(f) != FRAME_DATA for f in frames):
        sys.exit('bad frame length')
    frames = frames + [bytes(FRAME_DATA)] * (a.frames - len(frames))
    if a.flags10 == 'stock':
        hdr[4] = bytearray(b'\x10' + b'\x00' * 7)
    if a.checksum == 'stock':
        ftr[1][6:8] = checksum(frames).to_bytes(2, 'big')
    out = emit(hdr, frames, ftr)
    h2, f2, t2 = parse_bin(out)
    assert check_crcs(h2, f2, out) == 0
    write_fs(a.out, out)
    print(f'{a.out}: {len(f2)} frames, flags10={bytes(h2[4]).hex()}, '
          f'0x0A={bytes(t2[1]).hex()}, {len(out)} bytes')


if __name__ == '__main__':
    main()
