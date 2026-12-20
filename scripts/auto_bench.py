#!/usr/bin/env python3
"""AUTO without a trigger on our own FPGA design (reg 0x0C), checked on the scope.

Until 2026-12-19 AUTO read the memory while the FPGA was writing it whenever the
trigger level missed the signal: 14.5 phase breaks per record at 125 MS/s, about
one at slow rates (EXP-101). Now it asks for a record, so none may have a break.

A sine of known frequency is fitted to each 64-sample piece of a record; a jump
in phase between two pieces is a break.

Setup: JDS6600 CH1 and CH2 -> scope CH1 and CH2, either way round,
guest-ownfpga-coldtrace.
  python3 scripts/auto_bench.py             run on the bench
  python3 scripts/auto_bench.py --selftest  the detector, no hardware
"""
import os
import re
import sys
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from exp22_stability import fresh_frame, grab_frame, load_rates  # noqa: E402
from trig_pos_bench import own_design  # noqa: E402

CODES = (0x00, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x11, 0x12, 0x13, 0x14)
OFF = 90                               # a trigger level above any signal; ON is measured
W, CYCLE = 64, 37.3                    # samples per piece, samples per signal period
MAX_RES = 2.0                          # counts left over; clean records leave 0.6 to 0.8


def breaks(v, step=1):
    """(phase breaks, leftovers) of a sine of CYCLE samples per period. step 2: v is pair means."""
    v = np.asarray(v, float)
    w = 2 * np.pi / CYCLE * step * np.arange(len(v))
    a = np.column_stack([np.sin(w), np.cos(w), np.ones(len(v))])
    res = (v - a @ np.linalg.lstsq(a, v, rcond=None)[0]).std()
    p, k = [], W // step
    for i in range(0, len(v) - k + 1, k):
        c = np.linalg.lstsq(a[i:i + k], v[i:i + k], rcond=None)[0]
        p.append(np.arctan2(c[1], c[0]))
    d = np.angle(np.exp(1j * np.diff(p)))
    return int((abs(d) > np.radians(25)).sum()), float(res)


def best_rate(fs):
    """Records a second the firmware's own waits allow without a trigger, trigger
    mid-record (acq_force.h: half a fill, the pause, the other half)."""
    def fill(n):
        return int(n / fs * 1000) + 1
    return 1000.0 / (fill(512) + max(30, fill(1024) // 4) + fill(512) + 1)


def selftest():
    rng, bad = np.random.default_rng(3), 0
    for _ in range(400):
        t = np.arange(1024) + rng.uniform(0, 1000)
        for cut in (0, rng.integers(40, 984)):           # whole, then joined from two moments
            jump = rng.uniform(5, CYCLE - 5) if cut else 0
            v = np.round(112 + 38 * np.sin(2 * np.pi / CYCLE * (t + jump * (np.arange(1024) >= cut))) + rng.normal(0, .6, 1024))
            b, r = breaks(v)
            bad += (b > 0 or r > MAX_RES) != bool(cut)
    print("selftest: %s (400 whole records passed, 400 joined ones caught)" % ("FAILED, %d wrong" % bad if bad else "passed"))
    return bad


def main():
    from bench import JDS6600, Scope
    sc, j, res, fs_of = Scope(), JDS6600("/dev/ttyUSB0"), [], load_rates()
    fs_of[5] = 62.5e6
    ok, reply = own_design(sc)
    if not ok:
        print("The FPGA is not running our design, so nothing was measured:\n  %s" % reply)
        return 2

    def rec(name, ok, detail=""):
        res.append(bool(ok))
        print("  %s %-40s %s" % ("PASS" if ok else "FAIL", name, detail), flush=True)

    def forced():
        """Records handed over so far that no trigger made."""
        return int(re.search(r"made on request \(AUTO, no trigger\): (\d+)", sc.cmd("status", timeout=8.0)).group(1))

    def freq(f):
        for c in (1, 2):
            j.freq(f, c)

    def rate(code):
        freq(round(fs_of[code] / CYCLE, 2 if fs_of[code] < 1e6 else 0))
        return sc.timebase(code)

    def look(code, n, step=1, post=0):
        """Worst breaks and leftovers of n fresh records, both channels."""
        b = r = 0
        for k in range(n):
            fr = fresh_frame(sc, commits=3 if k == 0 else 1, timeout=10 + 8 * (1024 + post) / fs_of[code])
            for c in ("ch1", "ch2"):
                v = np.asarray(fr[c], float)
                x = breaks((v[0::2] + v[1::2]) / 2 if step == 2 else v, step)
                b, r = max(b, x[0]), max(r, x[1])
        return b, r

    def cadence(seconds=4.0):
        a, t = forced(), time.time()
        time.sleep(seconds)
        return (forced() - a) / (time.time() - t)

    def hold_gen(seconds):
        g = grab_frame(sc)["gen"]
        time.sleep(seconds)
        return (grab_frame(sc)["gen"] - g) // 2

    try:
        print(sc.cmd("version").strip())
        sc.cmd("mode scope"); sc.cmd("fpga scope acquire normal"); sc.cmd("fpga scope edge rising")
        sc.cmd("fpga scope hpos 160"); sc.trigger_mode("auto")
        for c in (1, 2):
            j.waveform("sine", c); j.offset(0, c); j.amp(1.4, c); sc.vdiv(c, 5)
        j.output(True, True)
        # Where the signal sits depends on the offset, which a reboot resets.
        rate(0x0D); sc.trigger_level(OFF); v = np.asarray(fresh_frame(sc, 4)["ch1"], float)
        mid = (v.min() + v.max()) / 2
        ON = int(round((mid - 100) * 168 / 256))
        sc.trigger_level(ON); fresh_frame(sc, 4); a = forced(); fresh_frame(sc, 4)
        rec("level %d is on the signal" % ON, 50 < v.max() - v.min() < 110 and forced() == a, "%d to %d counts" % (v.min(), v.max()))
        if not res[-1]:
            return 1

        for code in CODES:
            n = 6 if fs_of[code] > 4000 else 3
            rate(code); sc.trigger_level(ON); look(code, 1)
            a = forced(); on = look(code, n); b = forced()
            sc.trigger_level(OFF); look(code, 1)
            c = forced(); off = look(code, n); d = forced()
            good = on[0] == off[0] == 0 and max(on[1], off[1]) < MAX_RES and b == a and d - c >= n
            rec("%02X, %g MS/s" % (code, fs_of[code] / 1e6), good,
                "breaks %d on the level, %d off it; leftovers %.2f, %.2f; %d and %d records without a trigger"
                % (on[0], off[0], on[1], off[1], b - a, d - c))

        for code in (0x04, 0x0D, 0x10, 0x12):
            rate(code); sc.trigger_level(OFF); look(code, 1)
            most = best_rate(fs_of[code])
            x = cadence(max(4.0, 30 / most))          # 30 records: one more or less is 3%
            rec("%02X keeps moving" % code, x >= 0.9 * most, "%.1f records a second without a trigger, %.1f possible" % (x, most))

        for mode, code in (("peak", 0x10), ("average", 0x10), ("average", 0x0B)):
            rate(code); sc.cmd("fpga scope acquire " + mode); sc.trigger_level(OFF)
            x = look(code, 4, 2 if mode == "peak" else 1)
            # a pair's lowest and highest lie up to two samples apart: more is left over
            rec("%s at %02X, off the level" % (mode, code), x[0] == 0 and x[1] < (4.0 if mode == "peak" else MAX_RES), "breaks %d, leftovers %.2f" % x)
        sc.cmd("fpga scope acquire normal")
        for tx in (-240, 400, -20000):
            rate(0x0D); sc.cmd("fpga scope hpos %d" % tx)
            x = look(0x0D, 4, post=max(0, -tx)); rec("column %d, off the level" % tx, x[0] == 0 and x[1] < MAX_RES, "breaks %d, leftovers %.2f" % x)
        sc.cmd("fpga scope hpos 160")

        # A record asked for in AUTO must not reach NORMAL or SINGLE. 0x12 is slow
        # enough (0.2 s from the request) that some are still on their way.
        rate(0x12)
        for mode in ("normal", "single"):
            worst = 0
            for k in range(6):
                sc.trigger_mode("auto"); sc.trigger_level(OFF); fresh_frame(sc, 2, timeout=12); time.sleep(0.07 * k)
                sc.trigger_mode(mode); worst = max(worst, hold_gen(1.5))
            rec("%s after AUTO holds" % mode.upper(), worst == 0, "%d records came without a trigger" % worst)
        a = forced(); sc.trigger_level(ON); time.sleep(2.5)
        rec("... and SINGLE takes one real record", hold_gen(1.5) == 0 and single_done(sc) and forced() == a, "")

        # A slow signal must keep its trigger, and get it back quickly.
        sc.trigger_mode("auto"); sc.trigger_level(ON)
        for f, code in ((2.0, 0x04), (2.0, 0x0D), (2.0, 0x10)):
            freq(f); sc.timebase(code); fresh_frame(sc, 3, timeout=12)
            a = forced(); time.sleep(6.0); b = forced()
            rec("%g Hz at %02X keeps its trigger" % (f, code), b - a <= 1, "%d records without a trigger in 6 s" % (b - a))
        freq(20.0); sc.timebase(0x0D); sc.trigger_level(OFF); fresh_frame(sc, 4, timeout=12); sc.trigger_level(ON)
        time.sleep(0.5); a = forced(); time.sleep(3.0); b = forced()
        rec("the trigger comes back", b - a == 0, "%d records without a trigger, 0.5 to 3.5 s after" % (b - a))

        sc.timebase(0x14); sc.trigger_level(OFF); t = time.time(); reply = sc.timebase(0x10)
        rec("a slow fill does not block a key", "NOT" not in reply.upper() and time.time() - t < 1.0, "%.2f s" % (time.time() - t))
    finally:
        sc.trigger_mode("auto"); sc.cmd("fpga scope acquire normal"); sc.cmd("fpga scope hpos 160")
        for c in (1, 2):
            j.amp(1.0, c); j.freq(1000, c); sc.vdiv(c, 5)
        j.output(False, False); sc.trigger_level(0); sc.timebase(0x10)
    print("%d/%d passed" % (sum(res), len(res)))
    return 0 if res and all(res) else 1


def single_done(sc):
    return "trig_state=done" in sc.cmd("ui dump", timeout=8.0)


if __name__ == "__main__":
    if "--help" in sys.argv or "-h" in sys.argv:
        print(__doc__); sys.exit(0)
    sys.exit(selftest() if "--selftest" in sys.argv else main())
