#!/usr/bin/env python3
"""Sample rates of our own FPGA design, up to 125 MS/s, checked on the scope.

The rate comes from the signal: a generator sine of known frequency must land
where the firmware's rate table says. The same fit also finds readings with a
wrong bit in them, which is what a badly timed converter clock looks like.

Setup: JDS6600 CH1 -> scope CH1 and CH2 -> CH2, guest-ownfpga-coldtrace.
  python3 scripts/speed_bench.py             run on the bench
  python3 scripts/speed_bench.py --selftest  the maths, no hardware
"""
import os
import re
import sys
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from exp22_stability import fresh_frame, load_rates  # noqa: E402
from trig_pos_bench import own_design  # noqa: E402

FAST = (0x00, 0x04, 0x05, 0x06, 0x08)                # each divider of the fast recorder
CODES = range(0x15)


def sine_fit(v):
    """Best sine through v: (cycles per sample, amplitude, residuals)."""
    v = np.asarray(v, float)
    n, t = len(v), np.arange(len(v))
    s = np.abs(np.fft.rfft((v - v.mean()) * np.hanning(n)))
    k = int(np.argmax(s[2:]) + 2)

    def solve(f):
        a = np.column_stack([np.sin(2 * np.pi * f * t), np.cos(2 * np.pi * f * t), np.ones(n)])
        c = np.linalg.lstsq(a, v, rcond=None)[0]
        return v - a @ c, float(np.hypot(c[0], c[1]))

    lo, hi = (k - 1) / n, (k + 1) / n
    for _ in range(5):
        fs = np.linspace(lo, hi, 21)
        i = int(np.argmin([np.sum(solve(f)[0] ** 2) for f in fs]))
        lo, hi = fs[max(i - 1, 0)], fs[min(i + 1, 20)]
    f = (lo + hi) / 2
    r, amp = solve(f)
    return f, amp, r


def wild(r):
    """Readings further out than noise and a generator's distortion explain."""
    return int(np.sum(np.abs(r) > max(8.0, 6 * 1.4826 * float(np.median(np.abs(r))))))


def leftovers(v, per):
    """How many readings at the start of the record don't belong to its sine.

    They are the end of the previous record: the trigger was accepted before the
    part ahead of it had been refilled (2026-12-18, up to 120 at 125 MS/s)."""
    v, t = np.asarray(v, float), np.arange(len(v))
    w = 2 * np.pi * t / per
    a = np.column_stack([np.sin(w), np.cos(w), np.sin(2 * w), np.cos(2 * w), np.ones(len(v))])
    r = np.abs(v - a @ np.linalg.lstsq(a[200:], v[200:], rcond=None)[0])
    i = np.where(r[:200] > max(6 * r[200:].std(), 10))[0]
    return int(i.max()) + 1 if len(i) else 0


def bit_order(v):
    """The two data bits whose exchange makes the sine cleaner, or None if the
    converter's bits are in the right order. (CH2's 2/3 and 0/1 were exchanged in
    our pin list until 2026-12-19: an error of 3 counts that looked like noise.)
    Clipping fools it, so the sine must fit the range."""
    raw = np.asarray(v).astype(int) + 28                 # the firmware stores code - 28
    best, swap = sine_fit(raw)[2].std(), None
    for a in range(8):
        for b in range(a):
            d = ((raw >> a) ^ (raw >> b)) & 1
            e = sine_fit(raw ^ (d << a) ^ (d << b))[2].std()
            if e < best:
                best, swap = e, (b, a)
    return swap


def selftest():
    rng, t, bad = np.random.default_rng(3), np.arange(1024), []
    v = np.round(128 + 90 * np.sin(2 * np.pi * t / 37.3 + 1) + rng.normal(0, 1, 1024))
    f, a, r = sine_fit(v)
    if abs(f * 37.3 - 1) > 1e-4 or abs(a - 90) > 1 or wild(r):
        bad.append("clean sine: f*T=%f amp=%f wild=%d" % (f * 37.3, a, wild(r)))
    late = v.astype(int).copy()                      # bit 5 arrives a sample late, now and then
    for i in rng.choice(np.arange(1, 1024), 60, replace=False):
        late[i] = (int(v[i]) & ~32) | (int(v[i - 1]) & 32)
    if not np.any(late != v) or not wild(sine_fit(late)[2]):
        bad.append("a late data bit went unnoticed")
    raw = v.astype(int) + 28
    def swapped(b):
        d = ((raw >> b) ^ (raw >> (b + 1))) & 1
        return bit_order((raw ^ (d << b) ^ (d << (b + 1))) - 28)
    if bit_order(v) is not None or swapped(2) != (2, 3) or swapped(0) != (0, 1):
        bad.append("bit order: exchanged data bits went unnoticed")
    if abs(sine_fit(np.sin(2 * np.pi * t / 39.0))[0] * 37.3 - 1) < 0.01:
        bad.append("a 4% rate error went unnoticed")
    v = np.round(60 + 60 * np.sin(2 * np.pi * t / 23.37) + rng.normal(0, 1, 1024))
    old = np.r_[np.roll(v, 9)[:14], v[14:]]
    if leftovers(v, 23.37) or not 10 <= leftovers(old, 23.37) <= 14:
        bad.append("leftovers: %d clean, %d of 14" % (leftovers(v, 23.37), leftovers(old, 23.37)))
    print("selftest:", "FAILED " + "; ".join(bad) if bad else "passed")
    return int(bool(bad))


def main():
    from bench import JDS6600, Scope
    sc, j, res, fs_of = Scope(), JDS6600("/dev/ttyUSB0"), [], load_rates()
    fs_of[0x05] = 62.5e6                             # our design's; the table's own entry is stock's
    ok, reply = own_design(sc)
    if not ok:
        print("The FPGA is not running our design, so nothing was measured:\n  %s" % reply)
        return 2

    def rec(name, ok, detail=""):
        res.append(bool(ok))
        print("  %s %-44s %s" % ("PASS" if ok else "FAIL", name, detail), flush=True)

    def tone(code, per):
        f = round(fs_of[code] / per, 1 if fs_of[code] < 1e6 else 0)
        j.freq(f, 1); j.freq(f, 2); sc.timebase(code); time.sleep(0.5)
        return f

    frame = lambda code, n=3: np.array(fresh_frame(sc, commits=n, timeout=8.0 + 4096 / fs_of[code])["ch1"])
    try:
        print(sc.cmd("version").strip())
        sc.cmd("mode scope"); sc.cmd("fpga scope edge rising"); sc.cmd("fpga scope hpos 125"); sc.cmd("fpga scope acquire normal")
        sc.trigger_mode("auto"); sc.trigger_level(0); sc.vdiv(1, 7)
        j.waveform("sine", 1); j.offset(0, 1); j.amp(7.0, 1); j.output(True, False)   # 10 V clips CH1

        # 1. Which clock edge reads each converter cleanly, at full speed. The
        # same signal at 12.5 MS/s, through the tested engine, is the yardstick.
        # "0F": bit 0 / 1 = CH1 / CH2 on the falling edge; it boots as 03.
        sc.vdiv(2, 7); j.waveform("sine", 2); j.offset(0, 2); j.amp(7.0, 2); j.output(True, True)
        both = lambda code, n=3: [np.array(v) for v in (lambda f: (f["ch1"], f["ch2"]))(fresh_frame(sc, commits=n, timeout=8.0))]
        for code in (0x07, 0x04):
            f = round(fs_of[code] / 211.3); j.freq(f, 1); j.freq(f, 2); sc.timebase(code); time.sleep(0.5)
            if code == 0x07:
                vs = both(code); base = [sine_fit(v) for v in vs]
                for i, (c, a, r) in enumerate(base):
                    print("  12.5 MS/s yardstick CH%d: amplitude %.1f counts, residual %.2f, wild %d" % (i + 1, a, r.std(), wild(r)))
                    swap = bit_order(vs[i])
                    rec("CH%d's data bits are in order" % (i + 1), swap is None, "" if swap is None else "%d and %d exchanged" % swap)
                rec("both channels carry the generator", all(a > 30 and r.std() < 8 for c, a, r in base))
                # The level goes on CH1's middle: near a peak, hysteresis keeps the
                # other edge from arming and NORMAL mode waits for ever.
                sc.trigger_level(int(round((int(vs[0].min()) + int(vs[0].max())) / 2 + 28 - 128)))
                continue
            eye = {}
            for edge in (0, 1):
                sc.seq(0x0F, 3 * edge); both(code)       # the first records may mix settings
                fs4 = [[sine_fit(v)[2] for v in both(code, 1)] for _ in range(6)]
                for i in (0, 1):
                    rs = [f[i] for f in fs4]
                    eye[i, edge] = (float(np.mean([r.std() for r in rs])), sum(int(np.sum(np.abs(r) > 16)) for r in rs))
                    print("  CH%d on the %s edge: residual %.2f counts, %d of 6144 off by more than 16" % ((i + 1, ("rising", "falling")[edge]) + eye[i, edge]))
            for i, boot in ((0, 1), (1, 1)):
                rec("CH%d is clean at 125 MS/s as it boots" % (i + 1), eye[i, boot][1] == 0 and eye[i, boot][0] < 1.5 * max(base[i][2].std(), 1.5))
        sc.seq(0x0F, 0x03)

        # 2. Every rate, from two tones each, on both channels
        for code in CODES:
            err, w = [], 0
            for per in (37.3, 211.3):
                f = tone(code, per); fr = fresh_frame(sc, commits=3, timeout=8.0 + 4096 / fs_of[code])
                for ch in ("ch1", "ch2"):
                    c, a, r = sine_fit(fr[ch]); err.append(c * fs_of[code] / f - 1); w += wild(r)
            rec("0x%02X is %.6g MS/s" % (code, fs_of[code] / 1e6), max(map(abs, err)) < 1e-3 and w == 0,
                "%s%%, %d wild" % (" / ".join("%+.4f" % (100 * e) for e in err), w))

        # 2b. The part before the trigger is always this record's own. The signal is
        # fast, so nearly every trigger comes the moment the recorder allows it.
        sc.trigger_mode("normal")
        for code in FAST[1:] + (0x07,):
            for tx in ((125, 225, 365) if code == 0x04 else (125,)):   # centre, on screen, off it (#200)
                sc.cmd("fpga scope hpos %d" % tx); f = tone(code, 23.37)
                n = [leftovers(frame(code, 3 if k == 0 else 1), fs_of[code] / f) for k in range(40 if code == 0x04 else 12)]
                rec("0x%02X starts with its own samples, column %d" % (code, tx), not any(n), "%d of %d records, up to %d" % (sum(x > 0 for x in n), len(n), max(n)))
        sc.cmd("fpga scope hpos 125")

        # 3. The trigger, at mid-record with the chosen edge
        sc.trigger_mode("normal")
        for code in FAST[1:] + (0x07, 0x0B):
            for edge, sign in (("rising", 1), ("falling", -1)):
                sc.cmd("fpga scope edge " + edge); tone(code, 61.7); n = good = 0
                for i in range(8):
                    v = frame(code, 3 if i == 0 else 1); n += 1
                    good += sign * (float(v[514:518].mean()) - float(v[507:511].mean())) > 0
                rec("0x%02X triggers on %s edges" % (code, edge), good == n, "%d of %d" % (good, n))
        sc.cmd("fpga scope edge rising"); sc.trigger_mode("auto")

        # 4. Peak detect and averaging step aside where the FPGA has none, and return
        for m, yes, no in (("peak", (0x07, 0x09, 0x10), (0x04, 0x08)), ("average", (0x0B, 0x10), (0x04, 0x07, 0x0A))):
            sc.cmd("fpga scope acquire " + m); got = []
            for code in yes + no:
                sc.timebase(code); time.sleep(1.0)
                got.append(re.search(r"FPGA (\w+)", sc.cmd("fpga scope acquire")).group(1) == m)
            rec("%s only where it works" % m, got == [True] * len(yes) + [False] * len(no), str(got))
    finally:
        sc.seq(0x0F, 0x03); sc.cmd("fpga scope acquire normal"); sc.cmd("fpga scope edge rising"); sc.trigger_mode("auto")
        sc.cmd("fpga scope hpos 125"); sc.trigger_level(0); sc.vdiv(1, 5); sc.vdiv(2, 5); sc.timebase(0x10); j.amp(1.0, 1); j.freq(1000, 1); j.output(False, False)
    print("%d/%d" % (sum(res), len(res)))
    return 0 if all(res) else 1


if __name__ == "__main__":
    sys.exit(selftest() if "--selftest" in sys.argv else main())
