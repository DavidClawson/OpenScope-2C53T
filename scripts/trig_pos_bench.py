#!/usr/bin/env python3
"""Trigger position on our own FPGA design (reg 0x0B), checked on the scope.

The known right answers: the fitted sine must cross the trigger level, in the
chosen direction, AT the index the firmware reports, and its phase there must
be the same at every position -- also when that index is far outside the
record. Three tones that share no short common period leave no room for a
whole-cycle error to pass.

Setup: JDS6600 CH1 -> scope CH1, guest-ownfpga-coldtrace.
  python3 scripts/trig_pos_bench.py             run on the bench
  python3 scripts/trig_pos_bench.py --selftest  the maths, no hardware
"""
import math
import os
import re
import sys
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from exp22_stability import fresh_frame, grab_frame, load_rates  # noqa: E402

TONES = (37.0, 101.0, 487.0)
# The trigger position is in samples of the 250 on the screen since #200
# (2026-12-29): trig_pos.h. Before that it was a column of 320.
C, X_MIN, X_MAX = 125, 6, 244          # TRIG_POS_CENTRE, _X_MIN, _X_MAX
D_AFTER = 57344                        # TRIG_POS_D_AFTER: the furthest look past the trigger
FIRE_OFFSET = 28                       # TRIG_LEVEL_FIRE_OFFSET: fires at code - 28 in record units
# Standard deviation of the trigger's position over STILL_N records of the
# 101 Hz sine. Measured 2026-12-18: 0.47 and 0.48 samples with the trigger on
# the screen, 0.42 and 0.39 with it 1280 samples off. The check used to allow a
# spread of 1.5 over 6 records, which that noise alone breaks 1 time in 6.
STILL_N, STILL_SD = 20, 0.75
# In peak detect the trigger is early: it sees each pair's maximum, which crosses
# a rising level before the pair's middle does. Measured 2026-12-19 on the 101 Hz
# sine, 24 records each: 1.66 samples on the screen and 1.60 off it, spread 0.57
# and 0.52. One record against a limit around zero failed now and then, so this is
# the mean of PEAK_N, and how far it may be from PEAK_EARLY.
PEAK_N, PEAK_EARLY, PEAK_TOL = 12, -1.6, 1.3


def fit(rec, f, fs, at):
    """Least-squares sine of known frequency: (value, slope per sample, phase) at index `at`."""
    n = np.arange(len(rec)) - float(at)
    w = 2 * math.pi * f / fs
    a = np.column_stack([np.sin(w * n), np.cos(w * n), np.ones(len(rec))])
    (s, c, m), *_ = np.linalg.lstsq(a, np.asarray(rec, float), rcond=None)
    return c + m, s * w, math.atan2(c, s)


def phase_err(p, ref, f, fs):
    """Phase difference in samples."""
    d = math.atan2(math.sin(p - ref), math.cos(p - ref))
    return d / (2 * math.pi * f) * fs


def selftest():
    rng = np.random.default_rng(1)
    fs, bad = 12500.0, 0
    for f in TONES:
        for at in (512, 0, 1008, -900, -20000):
            for shift in (0, 7):       # negative control: an index 7 samples wrong must show
                n = np.arange(1024) - at
                r = np.round(100 + 45 * np.sin(2 * math.pi * f / fs * n) + rng.normal(0, 1, 1024))
                v, sl, p = fit(r, f, fs, at + shift)
                e = phase_err(p, 0.0, f, fs)
                ok = abs(e - shift) < 0.6 and (shift or (sl > 0 and abs(v - 100) < 1.5))
                bad += not ok
                if not ok:
                    print("FAIL f=%g at=%d shift=%d: err %.2f value %.1f" % (f, at, shift, e, v))
    # the stillness limit: passes the measured noise, catches a trigger that jumps by 2 samples
    runs = lambda jump: [np.std(rng.normal(0, 0.45, STILL_N) + jump * rng.integers(0, 2, STILL_N), ddof=1)
                         > STILL_SD for _ in range(2000)]
    false, caught = np.mean(runs(0)), np.mean(runs(2))
    print("stillness limit: %.1f%% false alarms, catches %.0f%% of 2-sample jumps" % (100 * false, 100 * caught))
    bad += false > 0.005 or caught < 0.95
    # the peak limit: the same, with the 0.35 the single reference record adds
    off = lambda jump: np.mean([abs(rng.normal(jump, 0.57, PEAK_N).mean() + rng.normal(0, 0.35)) > PEAK_TOL
                                for _ in range(4000)])
    false, caught = off(0), min(off(-2), off(2))
    print("peak limit: %.1f%% false alarms, catches %.0f%% of 2-sample shifts" % (100 * false, 100 * caught))
    bad += false > 0.005 or caught < 0.95
    print("selftest:", "FAILED" if bad else "passed")
    return bad


def own_design(sc):
    """True if the FPGA runs OUR design. The firmware's version line only says
    what it tried to load: without a real power cycle the FPGA keeps stock's
    design, whose records look plausible and are wrong here (2026-12-18)."""
    t = sc.cmd("spi3 opread 0E 8", timeout=6.0)
    m = re.search(r"op 0E: s=(\w\w) (\w\w) (\w\w)", t)
    return bool(m) and m.group(2) == "C3" and m.group(3) == "0E", t.strip()


def main():
    from bench import JDS6600, Scope
    sc, j, res, fs_of = Scope(), JDS6600("/dev/ttyUSB0"), [], load_rates()

    ok, reply = own_design(sc)
    if not ok:
        print("The FPGA is not running our design, so nothing was measured:\n  %s\n"
              "Switch off, unplug USB until the screen is dark, then start again." % reply)
        return 2

    def rec(name, ok, detail=""):
        res.append(bool(ok))
        print("  %s %-44s %s" % ("PASS" if ok else "FAIL", name, detail), flush=True)

    def hpos(tx=None):
        t = sc.cmd("fpga scope hpos" + ("" if tx is None else " %d" % tx))
        m = re.search(r"asked (?:sample|column) (-?\d+)", t)
        return (int(m.group(1)) if m else None), t

    def wait_s(tx, fs):                # a record, start to finish, with margin
        return 6.0 + 4.0 * max(0, 672 - tx) / fs

    def set_level(n):
        """Set the level and return where it fires, in record units, from the
        reply (`exactly N/16`, else `code 0x..`), not from a formula here."""
        t = sc.trigger_level(n)
        m = re.search(r"exactly (\d+)/16", t)
        if m:
            return int(m.group(1)) / 16.0 - FIRE_OFFSET
        return int(re.search(r"code 0x([0-9A-Fa-f]+)", t).group(1), 16) - FIRE_OFFSET

    fire = {"at": None}

    def check(name, f, tx, code, ref, rising=True):
        fs = fs_of[code]
        fr = fresh_frame(sc, commits=2, timeout=wait_s(tx, fs))
        at = fr["off"] + fr["tx"]
        x = np.asarray(fr["ch1"], float)
        v, sl, p = fit(x, f, fs, at)
        want = fire["at"]
        e = 0.0 if ref is None else phase_err(p, ref, f, fs)
        # one sample, plus 1.5 counts of noise at this slope, plus clock error
        tol = 1.0 + 1.5 / max(abs(sl), 0.1) + 1e-4 * abs(at)
        ok = (fr["anchor"] == 2 and fr["tx"] == tx and abs(e) <= tol and
              (sl > 0) == rising and abs(v - want) <= 1.5 + tol * abs(sl))
        rec(name, ok, "index %d, off by %+.2f smp, level %.1f (want %.1f), anchor %s, position %s"
            % (at, e, v, want, fr["anchor"], fr["tx"]))
        return p

    try:
        print(sc.cmd("version").strip())
        sc.cmd("mode scope"); sc.cmd("fpga scope peak off"); sc.cmd("fpga scope edge rising")
        j.waveform("sine", 1); j.amp(2.0, 1); j.offset(0, 1); j.output(True, False)
        sc.vdiv(1, 5); sc.timebase(0x10); fire["at"] = set_level(0); sc.trigger_mode("normal")

        for f in TONES:
            j.freq(f, 1); hpos(C); time.sleep(1.0)
            ref = check("%g Hz, centre" % f, f, C, 0x10, None)
            for tx in (X_MIN, X_MAX, -240, -1120, -20000) + ((C - D_AFTER,) if f == TONES[0] else ()) + (400, 1008):
                a, _ = hpos(tx)
                if a != tx:
                    rec("%g Hz, position %d accepted" % (f, tx), False, str(a)); continue
                check("%g Hz, position %d" % (f, tx), f, tx, 0x10, ref)

        f = 101.0; j.freq(f, 1); hpos(C); time.sleep(0.5)
        ref = check("reference", f, C, 0x10, None)
        hpos(-1120)
        ps = []
        for _ in range(STILL_N):
            fr = fresh_frame(sc, commits=1)
            ps.append(phase_err(fit(fr["ch1"], f, 12500.0, fr["off"])[2], ref, f, 12500.0))
        rec("stands still off the screen", np.std(ps, ddof=1) <= STILL_SD,
            "wanders by %.2f smp over %d records" % (np.std(ps, ddof=1), STILL_N))

        fire["at"] = set_level(-20); check("level moved while off the screen", f, -1120, 0x10, None)
        fire["at"] = set_level(0); sc.cmd("fpga scope edge falling")
        check("falling edge", f, -1120, 0x10, None, rising=False)
        sc.cmd("fpga scope edge rising")
        sc.cmd("fpga scope peak on"); ps = []; held = True
        for i in range(PEAK_N):
            fr = fresh_frame(sc, commits=2 if i == 0 else 1, timeout=wait_s(-1120, 12500.0))
            x = np.asarray(fr["ch1"], float)
            _, sl, p = fit(np.repeat((x[0::2] + x[1::2]) / 2, 2), f, 12500.0, fr["off"] + fr["tx"])
            ps.append(phase_err(p, ref, f, 12500.0)); held = held and fr["anchor"] == 2 and fr["tx"] == -1120 and sl > 0
        rec("peak detect", held and abs(np.mean(ps) - PEAK_EARLY) <= PEAK_TOL,
            "early by %.2f smp (want %.1f), mean of %d" % (-np.mean(ps), -PEAK_EARLY, PEAK_N))
        sc.cmd("fpga scope peak off"); check("peak detect off again", f, -1120, 0x10, ref)

        sc.timebase(0x12); hpos(-240); sc.timebase(0x10)
        far = C - (C + 240) * 5                     # 365 samples at 2.5 kS/s = 1825 at 12.5
        rec("time kept across timebases", hpos()[0] == far, "%d at 2.5 kS/s -> position %s at 12.5" % (C + 240, hpos()[0]))
        check("... and the record follows", f, far, 0x10, ref)
        sc.timebase(0x12); rec("... and back", hpos()[0] == -240, str(hpos()[0]))
        sc.timebase(0x10); hpos(C)

        sc.cmd("fpga scope hpos -99999"); rec("refuses past the end", hpos()[0] == C, str(hpos()[0]))

        # Keys: five presses left from the centre and five back
        for _ in range(4):
            if "move-focus position" in sc.cmd("mask"):
                break
            sc.cmd("btn move"); time.sleep(0.3)
        for b, want in (("left", list(range(C - 16, C - 81, -16))), ("right", list(range(C - 64, C + 1, 16)))):
            got = []
            for _ in want:
                sc.cmd("btn " + b); time.sleep(0.15); got.append(hpos()[0])
            rec("keys: " + b, got == want, str(got))

        while "move-focus vdiv" not in sc.cmd("mask"):
            sc.cmd("btn move"); time.sleep(0.3)

        # No trigger: AUTO keeps moving, without an anchor; NORMAL holds
        hpos(-1120); fresh_frame(sc, 2); j.output(False, False)
        time.sleep(0.5); g = grab_frame(sc)["gen"]; time.sleep(2.0)
        rec("NORMAL holds without a signal", grab_frame(sc)["gen"] - g <= 2)
        sc.trigger_mode("auto"); fr = fresh_frame(sc, 3, 12.0)
        rec("AUTO runs without a signal", fr["anchor"] == 0, "anchor %s" % fr["anchor"])
        j.output(True, False); time.sleep(0.5); check("signal back", f, -1120, 0x10, ref)
    finally:
        sc.cmd("fpga scope hpos %d" % C); sc.cmd("fpga scope peak off"); sc.cmd("fpga scope edge rising")
        sc.timebase(0x10); sc.trigger_level(0); sc.trigger_mode("auto"); j.output(False, False)
    print("%d/%d" % (sum(res), len(res)))
    return 0 if all(res) else 1


if __name__ == "__main__":
    sys.exit(selftest() if "--selftest" in sys.argv else main())
