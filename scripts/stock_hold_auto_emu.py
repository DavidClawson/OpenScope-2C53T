#!/usr/bin/env python3
"""Run stock V1.2.0's own page loader and hold-AUTO calibration in Unicorn (EXP-105).

The front end is a straight line per channel, bank and range: the trace sits at
ADC code 28 with the TRUTH page's baseline DAC value and at 228 with its upper
one. So this checks stock's algorithm (does it converge, from where, and what
upsets it), not the hardware.

  uv run --with 'unicorn>=2' python scripts/stock_hold_auto_emu.py APP_V1.2.0.bin TRUTH_PAGE.bin

--start blank   boot from an erased page, so from stock's defaults (default)
--start truth   start from the TRUTH page's own table
--dc N          leave N ADC codes of voltage on both inputs
--dead 1|2      that channel is stuck at code 128
--invert        front end with the wrong polarity (control: must not finish)
"""
import argparse
import hashlib
import random
import struct
import sys

from unicorn import UC_ARCH_ARM, UC_HOOK_CODE, UC_MODE_MCLASS, UC_MODE_THUMB, Uc
from unicorn.arm_const import (UC_ARM_REG_C1_C0_2, UC_ARM_REG_FPEXC, UC_ARM_REG_LR, UC_ARM_REG_PC,
                               UC_ARM_REG_R4, UC_ARM_REG_SL, UC_ARM_REG_SP, UC_CPU_ARM_CORTEX_M4)

SHA256 = "a17c5c35c97bb898f15672a1747bc1041d8ed507c16999ddba0d1e4e2ec0c760"
MS, TABLE = 0x200000F8, 0x20000358      # state structure; CH1 then CH2, 60 values each
LOAD, LOAD_END = 0x0802CD92, 0x0802D50A
HOLD_AUTO, PASS, PASS_END = 0x0800DF58, 0x08022AE4, 0x080240A4
STUBS = {0x08041CF0, 0x08025FC0}        # queue send; a call made once, at the end
RETURN = 0x08000100
MAX_PASSES = 1500


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("app")
    ap.add_argument("truth")
    ap.add_argument("--start", choices=("blank", "truth"), default="blank")
    ap.add_argument("--dc", type=float, default=0.0)
    ap.add_argument("--dead", type=int, choices=(1, 2))
    ap.add_argument("--invert", action="store_true")
    ap.add_argument("--noise", type=float, default=1.0, help="ADC codes rms")
    ap.add_argument("--timebase", type=int, default=10, help="ms[0x2D] when AUTO is held")
    a = ap.parse_args()

    app = open(a.app, "rb").read()
    if hashlib.sha256(app).hexdigest() != SHA256:
        sys.exit("not APP_2C53T_V1.2.0_251015.bin: the addresses here are for that file only")
    words = struct.unpack_from("<120H", open(a.truth, "rb").read(), 0x38)
    truth = [words[0::2], words[1::2]]

    u = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    u.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M4)
    for base, size in ((0x08000000, 0x100000), (0x20000000, 0x40000), (0x40000000, 0x30000), (0xE000E000, 0x1000)):
        u.mem_map(base, size)
    u.mem_write(0x08006000, b"\xff" * 4096)
    u.mem_write(0x08007000, app)
    u.reg_write(UC_ARM_REG_C1_C0_2, 0xF << 20)
    u.reg_write(UC_ARM_REG_FPEXC, 1 << 30)

    def stub(uc, addr, _size, _user):
        if addr in STUBS:
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

    u.hook_add(UC_HOOK_CODE, stub)

    def ms(off):
        return u.mem_read(MS + off, 1)[0]

    def table():
        return [struct.unpack("<60H", u.mem_read(TABLE + 120 * c, 120)) for c in (0, 1)]

    def run(start, end):
        u.reg_write(UC_ARM_REG_SP, 0x20030000)
        u.reg_write(UC_ARM_REG_SL, MS)
        u.reg_write(UC_ARM_REG_LR, RETURN | 1)
        u.emu_start(start | 1, end, count=3_000_000)
        if u.reg_read(UC_ARM_REG_PC) != end:
            sys.exit(f"stopped at {u.reg_read(UC_ARM_REG_PC):#x}, expected {end:#x}")

    def capture():
        """Fill both record buffers from the DAC values stock has set."""
        bank = 0 if ms(0x2D) >= 5 else 1 if ms(0x2D) == 4 or ms(0x14) == 3 else 2
        i = bank * 10 + min(ms(0x30) & 15, 9)
        for c, (dac, buf) in enumerate(((0x40007408, 0x6AA), (0x40001C34, 0xAAA))):
            code = struct.unpack("<I", u.mem_read(dac, 4))[0] & 0xFFF
            lo, hi = truth[c][i], truth[c][i + 30]
            mean = 28 + (-200 if a.invert else 200) * (code - lo) / (hi - lo) + a.dc
            if a.dead == c + 1:
                mean = 128
            u.mem_write(MS + buf, bytes(max(0, min(255, round(random.gauss(mean, a.noise)))) for _ in range(1024)))

    def report(name):
        d = sorted(abs(x - y) for c in (0, 1) for x, y in zip(table()[c], truth[c]))
        print(f"{name:7} within 8 of the truth: {sum(x <= 8 for x in d):3}/120   median {d[60]}  max {d[-1]}")

    random.seed(1)
    if a.start == "blank":
        u.reg_write(UC_ARM_REG_R4, 0x08006000)
        run(LOAD, LOAD_END)
    else:
        for c in (0, 1):
            u.mem_write(TABLE + 120 * c, struct.pack("<60H", *truth[c]))
    report("start")

    u.mem_write(MS + 0xF68, b"\x02")            # scope mode
    u.mem_write(MS + 0x2D, bytes([a.timebase]))
    u.mem_write(MS + 0x14, b"\x03")             # both channels on
    run(HOLD_AUTO, RETURN)
    passes = 0
    while ms(0x30) and passes < MAX_PASSES:
        capture()
        u.mem_write(MS + 0x32, bytes([40]))     # the captures it waits for before each pass
        run(PASS, PASS_END)
        passes += 1
    report("end")
    done = ms(0x30) == 0
    print(f"{'finished' if done else 'NOT finished'} after {passes} passes")
    return 0 if done else 1


if __name__ == "__main__":
    sys.exit(main())
