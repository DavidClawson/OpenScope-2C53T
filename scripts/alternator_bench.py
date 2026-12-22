#!/usr/bin/env python3
"""The alternator ripple screen against signals whose answer is known.

  python3 scripts/alternator_bench.py --selftest   the checks, no hardware
  python3 scripts/alternator_bench.py              part 1: JDS6600 CH1 -> scope CH1
  python3 scripts/alternator_bench.py --two-tone   part 2: JDS6600 CH1 and CH2, each
                                                   through 1 k, joined at scope CH1

Part 1: size and frequency of a sine, that a DC step is ignored, that no signal
reads as none, and that the scope is the same after as before (the same sine,
measured on a stored record, not only the settings read back).
Part 2: the shape. 1200 Hz plus 200 Hz of a known share has a known purity, on
both sides of the limit.

Settings > Alternator Ripple is opened with key presses, as a user would.
"""
import argparse
import math
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bench import JDS6600, Scope  # noqa: E402

NONE, NORMAL, RAISED, UNEVEN, HIGH = range(5)       # alt_verdict_t
NAMES = ("no ripple", "normal", "a bit high", "uneven", "high")
MENU_ITEM = 12
# Vpp, verdict. RMS = Vpp / (2 sqrt 2); limits 50 and 300 mV.
SINES = ((0.06, NORMAL), (0.10, NORMAL), (0.25, RAISED), (0.60, RAISED), (1.20, HIGH), (3.0, HIGH))
RMS_TOL, HZ_TOL = 0.08, 0.01    # the generator is good to 1-2 %, the gain table to a few
TONES = ((0.0, RAISED), (0.3, RAISED), (0.9, UNEVEN))   # 200 Hz over 1200 Hz amplitude


TWO_TONE_VPP = 0.5


def parse(txt):
    m = dict(re.findall(r"(\w+)=(-?[\d.]+)", txt))
    if "rms_mv" not in m:
        raise RuntimeError("no alternator line in: %r" % txt[:200])
    return {k: float(v) for k, v in m.items()}


class Run:
    def __init__(self, sc, jds, sleep=time.sleep):
        self.sc, self.jds, self.sleep, self.bad, self.n = sc, jds, sleep, 0, 0

    def check(self, ok, what):
        self.n += 1
        self.bad += not ok
        print("%s  %s" % ("PASS" if ok else "FAIL", what))

    def read(self, wait=6.0):
        """The settled numbers: after a change it may step several ranges,
        0.8 s each, and a new verdict must be seen twice."""
        self.sleep(wait)
        return parse(self.sc.cmd("ui alternator"))

    def open(self):
        self.sc.cmd("mode scope")               # the shell has no way straight to Settings
        self.sleep(0.5)
        self.sc.cmd("btn menu 3", timeout=10.0)
        self.sleep(0.5)
        self.sc.cmd("btn down %d" % MENU_ITEM, timeout=10.0)
        self.sc.cmd("btn ok")
        r = self.read(2.0)
        self.check(r["open"] == 1 and r["set"] == 1, "the screen opened and has the scope")

    def sines(self):
        for vpp, want in SINES:
            self.jds.amp(vpp)
            r = self.read()
            rms = vpp / (2 * math.sqrt(2)) * 1000
            self.check(abs(r["rms_mv"] / rms - 1) < RMS_TOL and abs(r["hz"] / 1200 - 1) < HZ_TOL
                       and r["verdict"] == want,
                       "%.2f Vpp: %.1f mV RMS (want %.1f), %.0f Hz, purity %.2f, range %d, %s (want %s)"
                       % (vpp, r["rms_mv"], rms, r["hz"], r["purity"], r["range"],
                          NAMES[int(r["verdict"])], NAMES[want]))

    def dc_step(self):
        self.jds.amp(0.25)
        a = self.read()
        self.jds.offset(5.0)
        b = self.read()
        self.jds.offset(0.0)
        self.check(abs(b["rms_mv"] / max(a["rms_mv"], 1e-3) - 1) < 0.05 and a["rms_mv"] > 50,
                   "+5 V DC: %.1f -> %.1f mV RMS" % (a["rms_mv"], b["rms_mv"]))

    def silent(self):
        self.jds.output(False, False)
        r = self.read()
        self.check(r["verdict"] == NONE, "generator off: %.1f mV RMS, %s"
                   % (r["rms_mv"], NAMES[int(r["verdict"])]))
        self.jds.output(True, False)

    def two_tone(self):
        self.jds.freq(200, ch=2)
        self.jds.amp(TWO_TONE_VPP)          # under 300 mV RMS with or without the halving
        for ratio, want in TONES:
            self.jds.output(True, ratio > 0)
            if ratio:
                self.jds.amp(ratio * TWO_TONE_VPP, ch=2)
            r = self.read()
            purity = 1 / (1 + ratio * ratio)
            self.check(abs(r["purity"] - purity) < 0.05 and r["verdict"] == want,
                       "200 Hz at %.1f of 1200 Hz: purity %.2f (want %.2f), %s (want %s)"
                       % (ratio, r["purity"], purity, NAMES[int(r["verdict"])], NAMES[want]))


def scope_view_of(sc):
    """The scope as the user has it: settings read back, and a stored record."""
    import numpy as np
    from exp22_stability import fresh_frame
    f = fresh_frame(sc)
    x = np.asarray(f["ch1"], float)[1:]
    m = re.search(r"trig_state.*", sc.cmd("ui dump"))
    k = int(np.argmax(np.abs(np.fft.rfft((x - x.mean()) * np.hanning(len(x)))[2:]))) + 2
    return float(x.std()), k, float(x.mean()), m.group(0).strip() if m else ""


def bench(args):
    sc, jds = Scope(args.scope_port), JDS6600(args.jds_port)
    r = Run(sc, jds)
    print(sc.version().strip())
    try:
        jds.waveform("sine")
        jds.freq(1200)
        jds.offset(0.0)
        jds.amp(1.0)
        jds.output(True, False)
        if args.two_tone:
            jds.waveform("sine", ch=2)
            jds.offset(0.0, ch=2)
            r.open()
            r.two_tone()
        else:
            sc.cmd("mode scope")
            time.sleep(2)
            before = scope_view_of(sc)
            r.open()
            r.sines()
            r.dc_step()
            r.silent()
            jds.amp(1.0)
            sc.cmd("btn menu")
            time.sleep(1)
            sc.cmd("mode scope")
            time.sleep(2)
            after = scope_view_of(sc)
            r.check(abs(after[0] - before[0]) < 0.05 * before[0] + 0.5 and abs(after[1] - before[1]) <= 1
                    and abs(after[2] - before[2]) < 3 and before[0] > 3,
                    "the scope is as it was: %s -> %s" % (before, after))
    finally:
        jds.output(False, False)
        sc.cmd("mode scope")
    print("%d of %d passed" % (r.n - r.bad, r.n))
    return r.bad != 0


class Fake:
    """Generator and scope in one. `fault` breaks it the way a real bug would."""

    def __init__(self, fault=""):
        self.fault, self.a, self.dc, self.on = fault, {1: 0.0, 2: 0.0}, 0.0, (True, False)

    def amp(self, v, ch=1): self.a[ch] = v
    def offset(self, v, ch=1): self.dc = v
    def output(self, a, b): self.on = (a, b)
    def freq(self, hz, ch=1): pass

    # What the firmware's shell takes (usb_debug.c); anything else is a script bug.
    KNOWN = re.compile(r"ui alternator|mode scope|btn (menu|down|ok)( \d+)?")

    def cmd(self, line, timeout=3.0):
        if not self.KNOWN.fullmatch(line):
            raise RuntimeError("the shell has no command %r" % line)
        a = [self.a[i + 1] / (2 * math.sqrt(2)) if self.on[i] else 0.0 for i in (0, 1)]
        rms = math.hypot(*a) * 1000
        if self.fault == "gain":
            rms *= 1.2
        if self.fault == "dc" and self.dc:
            rms *= 0.5
        purity = a[0] ** 2 / (a[0] ** 2 + a[1] ** 2) if a[0] else 0
        if self.fault == "shape":
            purity = 1.0
        if self.fault == "stuck":
            rms = 90.0
        v = NONE if rms < 5 else UNEVEN if purity < 0.75 else HIGH if rms >= 300 else RAISED if rms > 50 else NORMAL
        return ("alternator: open=1 set=1 have=1 range=4 rms_mv=%.1f pp_mv=0 hz=1200.0 purity=%.3f "
                "shape=1 verdict=%d rail=0" % (rms, purity, v))


def selftest():
    out = {}
    for fault in ("", "gain", "dc", "shape", "stuck"):
        print("--- %s" % (fault or "a scope that is right"))
        f = Fake(fault)
        r = Run(f, f, sleep=lambda s: None)
        r.open(); r.sines(); r.dc_step(); r.silent()
        amp = f.amp
        f.amp = lambda v, ch=1: amp(v * 0.5, ch)    # the two resistors
        r.two_tone()
        out[fault] = r.bad
    ok = out[""] == 0 and all(out[k] for k in out if k)
    print("selftest %s: failures per fault %s" % ("PASS" if ok else "FAIL", out))
    return not ok


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--selftest", action="store_true")
    ap.add_argument("--two-tone", action="store_true")
    ap.add_argument("--scope-port", default="/dev/ttyACM0")
    ap.add_argument("--jds-port", default="/dev/ttyUSB0")
    a = ap.parse_args()
    sys.exit(selftest() if a.selftest else bench(a))
