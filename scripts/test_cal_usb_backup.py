#!/usr/bin/env python3
"""The calibration backup over USB: device code against host script, no hardware.

firmware/src/util/cal_serve.c is compiled into a shared library and driven by
the real scripts/cal_usb_backup.py through a fake serial link. The link can also
corrupt, cut or change the transfer, because what matters most is that a bad
read is never saved under a good name.

The last class builds `guest-caldump` and fails if a flash erase or program
function is linked into it: the image is the one people run on a unit whose
calibration exists nowhere else.
"""

from __future__ import annotations

import contextlib
import ctypes
import importlib.util
import io
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
UTIL = ROOT / "firmware" / "src" / "util"
FIRMWARE = ROOT / "firmware"
UNIT3 = ROOT / "archive/factory_cal/unit3_pristine_mcu_settings_page_0x08006000.bin"
UNIT3_CRC = 0x711FB4A9      # what the device printed, issue #28
UID = bytes(range(0xA0, 0xAC))

spec = importlib.util.spec_from_file_location("cal_usb_backup", ROOT / "scripts/cal_usb_backup.py")
cub = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cub)

WRITE_FN = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.POINTER(ctypes.c_uint8), ctypes.c_uint32)


class CalServe(ctypes.Structure):
    """Mirrors cal_serve_t; FakeDevice checks the size against the C compiler."""
    _fields_ = [
        ("page", ctypes.c_void_p), ("page_len", ctypes.c_uint32), ("page_addr", ctypes.c_uint32),
        ("uid", ctypes.c_void_p), ("write", ctypes.c_void_p), ("dumps_sent", ctypes.c_uint32),
        ("line_len", ctypes.c_uint8), ("line_overflow", ctypes.c_bool), ("line", ctypes.c_char * 32),
    ]


_lib = None


def lib():
    global _lib
    if _lib is None:
        cc = shutil.which("cc") or shutil.which("gcc")
        if cc is None:
            raise unittest.SkipTest("no host C compiler")
        tmp = Path(tempfile.mkdtemp())
        shim = tmp / "shim.c"
        shim.write_text('#include "cal_serve.h"\nunsigned shim_size(void) { return sizeof(cal_serve_t); }\n')
        out = tmp / "libcalserve.so"
        subprocess.run([cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC", f"-I{UTIL}",
                        str(shim), str(UTIL / "cal_serve.c"), str(UTIL / "cal_backup_core.c"),
                        "-o", str(out)], check=True)
        _lib = ctypes.CDLL(str(out))
    return _lib


class FakeDevice:
    """The pyserial calls cub makes, wired to the real device code."""

    def __init__(self, page: bytes, mangle=None, fail_write_after=None):
        self.page = ctypes.create_string_buffer(page, len(page))
        self.uid = ctypes.create_string_buffer(UID, len(UID))
        self.out = bytearray()
        self.writes = []
        self.fail_write_after = fail_write_after
        self.mangle = mangle            # f(reply_number, bytes) -> bytes
        self.dump_replies = 0
        self.after_dump = None
        self.s = CalServe()
        self.cb = WRITE_FN(self._on_write)
        assert lib().shim_size() == ctypes.sizeof(CalServe), "CalServe is out of step with cal_serve.h"
        lib().cal_serve_init(ctypes.byref(self.s), self.page, ctypes.c_uint32(len(page)),
                             ctypes.c_uint32(0x08006000), self.uid, self.cb)

    def _on_write(self, data, n):
        if self.fail_write_after is not None and len(self.writes) >= self.fail_write_after:
            return False
        self.writes.append(n)
        self.out += ctypes.string_at(data, n)
        return True

    def write(self, data: bytes):
        before = len(self.out)
        for i in range(0, len(data), 64):
            chunk = data[i:i + 64]
            lib().cal_serve_feed(ctypes.byref(self.s), chunk, ctypes.c_uint32(len(chunk)))
        if b"cal dump" in data:
            self.dump_replies += 1
            if self.mangle:
                self.out[before:] = self.mangle(self.dump_replies, bytes(self.out[before:]))
            if self.after_dump:
                self.after_dump(self)

    def read(self, n: int) -> bytes:
        data, self.out = bytes(self.out[:n]), self.out[n:]
        return data

    def reset_input_buffer(self):
        self.out.clear()


def ask(dev: FakeDevice, data: bytes) -> bytes:
    dev.out.clear()
    dev.write(data)
    return bytes(dev.out)


class DeviceCommands(unittest.TestCase):
    def setUp(self):
        self.page = UNIT3.read_bytes()
        self.dev = FakeDevice(self.page)

    def test_info_reports_the_crc_the_lcd_showed(self):
        self.assertEqual(ask(self.dev, b"cal info\r"),
                         b"CALINFO v1 addr=08006000 len=4096 crc32=711FB4A9 "
                         b"uid=A0A1A2A3A4A5A6A7A8A9AAAB state=programmed\r\n")

    def test_dump_is_header_page_trailer(self):
        head, _, rest = ask(self.dev, b"cal dump\n").partition(b"\r\n")
        self.assertTrue(head.startswith(b"CALDUMP v1 "))
        self.assertEqual(rest, self.page + b"\r\nCALDUMP END\r\n")
        self.assertEqual(self.dev.s.dumps_sent, 1)
        self.assertLess(self.dev.writes[-1], 64, "the reply must end in a short packet")

    def test_command_split_across_packets(self):
        ask(self.dev, b"cal ")
        self.assertIn(b"CALINFO", ask(self.dev, b"info\r\n"))

    def test_blank_and_zeroed_pages_are_named(self):
        self.assertIn(b"state=blank", ask(FakeDevice(b"\xff" * 4096), b"cal info\r"))
        self.assertIn(b"state=zeroed", ask(FakeDevice(bytes(4096)), b"cal info\r"))

    def test_anything_else_is_one_error_line(self):
        for cmd in (b"mem write 0x08006000 0", b"cal restore force CONFIRM", b"fwapply", b"cal dump x",
                    b"AT+CGMI", b"A" * 500):
            reply = ask(self.dev, cmd + b"\r")
            self.assertTrue(reply.startswith(b"ERR"), cmd)
            self.assertEqual(reply.count(b"\r\n"), 1, cmd)
        self.assertIn(b"CALINFO", ask(self.dev, b"cal info\r"), "must recover after a long line")

    def test_echoed_replies_do_not_loop(self):
        reply = ask(self.dev, b"hello\r")
        self.assertEqual(ask(self.dev, reply), b"")
        self.assertEqual(ask(self.dev, b"\r\n\r\n"), b"")

    def test_interrupted_dump_is_not_counted(self):
        dev = FakeDevice(self.page, fail_write_after=10)
        ask(dev, b"cal dump\r")
        self.assertEqual(dev.s.dumps_sent, 0)


class HostBackup(unittest.TestCase):
    def setUp(self):
        self.page = UNIT3.read_bytes()
        self.dir = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.dir)
        real = cub.read_page
        cub.read_page = lambda link, timeout=0: real(link, 0.05)
        self.addCleanup(setattr, cub, "read_page", real)

    def run_backup(self, dev):
        with contextlib.redirect_stdout(io.StringIO()) as out, contextlib.redirect_stderr(io.StringIO()):
            rc = cub.backup(dev, self.dir)
        return rc, out.getvalue()

    def assert_refused(self, dev, pattern):
        with self.assertRaisesRegex(cub.BackupError, pattern):
            self.run_backup(dev)
        self.assertEqual(list(self.dir.iterdir()), [], "a refused backup must leave no file")

    def test_good_page_is_saved_byte_for_byte(self):
        dev = FakeDevice(self.page)
        rc, out = self.run_backup(dev)
        self.assertEqual(rc, 0)
        files = list(self.dir.iterdir())
        self.assertEqual([f.name for f in files], [f"2c53t-calibration-{UID.hex().upper()}-{UNIT3_CRC:08X}.bin"])
        self.assertEqual(files[0].read_bytes(), self.page)
        self.assertEqual(dev.s.dumps_sent, 2, "the page must be read twice")
        self.assertIn("711FB4A9", out)

    def test_running_it_again_is_harmless(self):
        self.run_backup(FakeDevice(self.page))
        self.assertEqual(self.run_backup(FakeDevice(self.page))[0], 0)
        self.assertEqual(len(list(self.dir.iterdir())), 1)

    def test_existing_file_with_other_content_is_kept(self):
        self.run_backup(FakeDevice(self.page))
        path = next(self.dir.iterdir())
        path.write_bytes(b"something else")
        with self.assertRaisesRegex(cub.BackupError, "different content"):
            self.run_backup(FakeDevice(self.page))
        self.assertEqual(path.read_bytes(), b"something else")

    def test_flipped_bit_is_refused(self):
        def flip(_, b):
            i = len(b) // 2
            return b[:i] + bytes([b[i] ^ 1]) + b[i + 1:]
        self.assert_refused(FakeDevice(self.page, flip), "CRC32 mismatch")

    def test_lost_packet_is_refused(self):
        self.assert_refused(FakeDevice(self.page, lambda _, b: b[:500] + b[564:]), "stopped early")

    def test_extra_bytes_are_refused(self):
        self.assert_refused(FakeDevice(self.page, lambda _, b: b[:500] + b"xx" + b[500:]), "lost or added")

    def test_one_bad_transfer_is_retried(self):
        dev = FakeDevice(self.page, lambda n, b: b[:900] if n == 1 else b)
        self.assertEqual(self.run_backup(dev)[0], 0)
        self.assertEqual(next(self.dir.iterdir()).read_bytes(), self.page)

    def test_page_that_changes_between_reads_is_refused(self):
        """Each read is self-consistent, so only comparing the two catches it."""
        dev = FakeDevice(self.page)
        dev.after_dump = lambda d: d.page.__setitem__(0x40, b"\x01")
        self.assert_refused(dev, "two reads")

    def test_blank_and_zeroed_pages_are_refused(self):
        self.assert_refused(FakeDevice(b"\xff" * 4096), "page is blank")
        self.assert_refused(FakeDevice(bytes(4096)), "page is zeroed")

    def test_overwritten_page_is_saved_as_suspect(self):
        rc, out = self.run_backup(FakeDevice(bytes(range(256)) * 16))
        self.assertEqual(rc, 2)
        self.assertIn("WARNING", out)
        self.assertIn("SUSPECT", next(self.dir.iterdir()).name)

    def test_erased_table_is_suspect(self):
        page = bytearray(self.page)
        page[0x030:0x130] = b"\xff" * 0x100
        self.assertEqual(self.run_backup(FakeDevice(bytes(page)))[0], 2)

    def test_another_image_is_reported(self):
        class Shell(FakeDevice):
            def write(self, data):
                self.out += b"Unknown command: cal info\r\n"
        with self.assertRaisesRegex(cub.BackupError, "caldump image running"):
            cub.read_header(Shell(self.page), "cal info", 0.05)


# Every name our source and the vendor HAL use to change MCU or W25Q flash.
FLASH_WRITER_RE = re.compile(
    r"flash_(unlock|lock|bank\w*unlock|\w*erase\w*|\w*program\w*|region_\w+|fs_\w+)"
    r"|w25q\w*|spi_flash\w*|fw_loader_\w+|fwl_\w+|cal_backup_(store|restore)|cmd_\w+|shell_\w+"
    r"|settings_store_\w+|user_system_data\w*", re.IGNORECASE)


def linked_functions(elf: Path) -> set[str]:
    text = subprocess.run(["arm-none-eabi-nm", str(elf)], check=True, capture_output=True, text=True).stdout
    return {f[2] for f in (line.split() for line in text.splitlines()) if len(f) == 3 and f[1] in "tTwW"}


class ImageIsReadOnly(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if shutil.which("arm-none-eabi-gcc") is None:
            raise unittest.SkipTest("arm-none-eabi-gcc not on PATH")
        cls.elves = {}
        for target in ("guest-caldump", "guest"):
            build = f"build-gate-ro-{target}"
            shutil.rmtree(FIRMWARE / build, ignore_errors=True)
            cls.addClassCleanup(shutil.rmtree, FIRMWARE / build, True)
            r = subprocess.run(["make", target, f"BUILD_DIR={build}"], cwd=FIRMWARE,
                               capture_output=True, text=True)
            if r.returncode:
                raise AssertionError(f"make {target} failed:\n{r.stderr[-2000:]}")
            cls.elves[target] = linked_functions(FIRMWARE / build / "firmware.elf")

    def test_no_flash_writer_is_linked(self):
        bad = sorted(f for f in self.elves["guest-caldump"] if FLASH_WRITER_RE.fullmatch(f))
        self.assertEqual(bad, [], "the backup image must not be able to write flash")
        self.assertIn("cal_serve_feed", self.elves["guest-caldump"])

    def test_the_check_sees_writers_in_a_normal_image(self):
        """Negative control: the same pattern must find them in `guest`."""
        bad = {f for f in self.elves["guest"] if FLASH_WRITER_RE.fullmatch(f)}
        self.assertTrue(any("erase" in f for f in bad) and any("program" in f for f in bad), sorted(bad))


if __name__ == "__main__":
    unittest.main()
