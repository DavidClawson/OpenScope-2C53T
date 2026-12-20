#!/usr/bin/env python3
"""Save a 2C53T's factory calibration page over USB, from the caldump image.

Flash openscope-2c53t-<version>-caldump.bin first (docs/install.md), leave the
USB cable in, then:

  python3 scripts/cal_usb_backup.py            # save into the current folder
  python3 scripts/cal_usb_backup.py -o DIR

It reads the page twice and saves it only if both reads are complete, match each
other and match the CRC32 the device computed from its own flash. The file is
the raw 4096 bytes of 0x08006000-0x08006FFF, which docs/install.md shows how to
write back. Nothing is written to the device.

Exit status: 0 saved, 1 no backup made, 2 saved but the page does not look like
factory calibration (the file name says SUSPECT).

Needs pyserial (pip install pyserial).
"""

from __future__ import annotations

import argparse
import importlib.util
import os
import re
import sys
import time
import zlib
from pathlib import Path
from typing import NamedTuple

SCRIPTS = Path(__file__).resolve().parent
AT32_VCP = (0x2E3C, 0x5740)
PAGE_ADDR = 0x08006000
PAGE_SIZE = 0x1000
HEADER_RE = re.compile(
    rb"(CALINFO|CALDUMP) v1 addr=([0-9A-F]{8}) len=(\d+) crc32=([0-9A-F]{8}) "
    rb"uid=([0-9A-F]{24}) state=([a-z]+)\r\n"
)
TRAILER = b"\r\nCALDUMP END\r\n"


class BackupError(Exception):
    """No usable backup was made; the message is for the user."""


class Header(NamedTuple):
    crc32: int
    uid: str
    state: str


def _load_decoder():
    spec = importlib.util.spec_from_file_location("cal_page_decode", SCRIPTS / "cal_page_decode.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def read_header(link, command: str, timeout: float) -> tuple[Header, bytes]:
    """Send a command; return its header and any bytes that followed it."""
    link.reset_input_buffer()
    link.write(f"\r{command}\r".encode())
    want = b"CALINFO" if command == "cal info" else b"CALDUMP"
    deadline = time.monotonic() + timeout
    buf = b""
    while time.monotonic() < deadline:
        buf += link.read(64)
        for m in HEADER_RE.finditer(buf):
            if m.group(1) != want:
                continue
            if int(m.group(2), 16) != PAGE_ADDR or int(m.group(3)) != PAGE_SIZE:
                raise BackupError(f"the device offered a different region: {m.group(0)!r}")
            return Header(int(m.group(4), 16), m.group(5).decode(), m.group(6).decode()), buf[m.end():]
    raise BackupError(
        "the device did not answer as the backup image. Is the caldump image running? "
        "Its screen says 'MCU saved-config sector' or shows rows of hex."
    )


def read_page(link, timeout: float = 5.0) -> tuple[Header, bytes]:
    """One `cal dump`: exactly 4096 bytes whose CRC32 is the one announced."""
    header, buf = read_header(link, "cal dump", timeout)
    need = PAGE_SIZE + len(TRAILER)
    deadline = time.monotonic() + timeout
    while len(buf) < need and time.monotonic() < deadline:
        buf += link.read(need - len(buf))
    if len(buf) < need:
        raise BackupError(f"the transfer stopped early ({min(len(buf), PAGE_SIZE)} of {PAGE_SIZE} bytes)")
    page, end = buf[:PAGE_SIZE], buf[PAGE_SIZE:need]
    if end != TRAILER:
        raise BackupError("bytes were lost or added during the transfer")
    crc = zlib.crc32(page)
    if crc != header.crc32:
        raise BackupError(f"CRC32 mismatch: device {header.crc32:08X}, received {crc:08X}")
    return header, page


def read_verified(link, timeout: float = 5.0, attempts: int = 3) -> tuple[Header, bytes]:
    """Two good reads that agree. A bad transfer is retried, a changed page is not."""
    info, _ = read_header(link, "cal info", timeout)
    if info.state != "programmed":
        raise BackupError(
            f"the calibration page is {info.state}: there is nothing left on this unit to back up"
        )
    reads = []
    for _ in range(2):
        for attempt in range(attempts):
            try:
                reads.append(read_page(link, timeout))
                break
            except BackupError as e:
                if attempt == attempts - 1:
                    raise
                print(f"  retrying: {e}", file=sys.stderr)
    if reads[0] != reads[1] or reads[0][0] != info:
        raise BackupError("two reads of the page differ; nothing was saved")
    return reads[0]


def looks_like_calibration(page: bytes) -> str | None:
    """None if stock would restore from this page, else why it would not."""
    dec = _load_decoder()
    ok, text = dec.check_signature(page)
    if not ok:
        return f"signature {text}"
    if dec.u16(page, dec.SENTINEL_OFFSET) in (0x0000, 0xFFFF):
        return "the calibration table's end marker is erased"
    return None


def save(page: bytes, header: Header, out_dir: Path, suspect: bool) -> Path:
    """Write, sync and read back. Never replaces a file with different content."""
    out_dir.mkdir(parents=True, exist_ok=True)
    tag = "SUSPECT-" if suspect else ""
    path = out_dir / f"2c53t-calibration-{tag}{header.uid}-{header.crc32:08X}.bin"
    if path.exists():
        if path.read_bytes() != page:
            raise BackupError(f"{path} exists with different content; move it away and run again")
        return path
    tmp = path.with_suffix(".tmp")
    with open(tmp, "wb") as f:
        f.write(page)
        f.flush()
        os.fsync(f.fileno())
    if tmp.read_bytes() != page:
        raise BackupError(f"{tmp} did not read back correctly")
    os.replace(tmp, path)
    return path


def find_port() -> str:
    from serial.tools import list_ports

    ports = sorted(p.device for p in list_ports.comports() if (p.vid, p.pid) == AT32_VCP)
    if not ports:
        raise BackupError(
            "no OpenScope USB port found. Flash the caldump image, let it start, "
            "and use a cable that carries data"
        )
    if len(ports) > 1:
        raise BackupError(f"more than one unit is connected; pick one with --port: {', '.join(ports)}")
    return ports[0]


def open_link(port: str, wait: float = 10.0):
    """Open exclusively. Linux's ModemManager may hold a new port for a moment."""
    import serial

    deadline = time.monotonic() + wait
    while True:
        try:
            return serial.Serial(port, 115200, timeout=0.2, write_timeout=2, exclusive=True)
        except (serial.SerialException, OSError) as e:
            if time.monotonic() > deadline:
                raise BackupError(f"cannot open {port}: {e}") from e
            time.sleep(0.5)


def backup(link, out_dir: Path) -> int:
    header, page = read_verified(link)
    problem = looks_like_calibration(page)
    path = save(page, header, out_dir, suspect=problem is not None)
    print(f"Saved {path.resolve()}")
    print(f"  4096 bytes, CRC32 {header.crc32:08X}, read twice and checked against the device")
    if problem:
        print(f"  WARNING: this does not look like factory calibration: {problem}.")
        print("  Keep the file, and ask on the project's issue tracker before flashing anything else.")
        return 2
    print("  Compare the CRC32 with the one on the device's screen, and keep a second copy elsewhere.")
    return 0


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Save the 2C53T factory calibration page over USB.")
    ap.add_argument("-o", "--out", type=Path, default=Path("."), metavar="DIR", help="folder to save into")
    ap.add_argument("--port", help="serial port (default: find it by USB ID)")
    args = ap.parse_args(argv)
    try:
        try:
            import serial
        except ImportError:
            raise BackupError("pyserial is not installed: pip install pyserial") from None
        try:
            with open_link(args.port or find_port()) as link:
                return backup(link, args.out)
        except (serial.SerialException, OSError) as e:
            raise BackupError(str(e)) from e
    except BackupError as e:
        print(f"No backup made: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
