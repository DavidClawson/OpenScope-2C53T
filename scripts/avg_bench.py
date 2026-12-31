#!/usr/bin/env python3
"""Averaging on our own FPGA design (reg 0x0A bit 2), checked on the scope.

Every check has a known right answer, and the same signal is also measured
WITHOUT averaging: where averaging should win, the plain mode must lose.

Setup: JDS6600 CH1 -> scope CH1, guest-ownfpga-coldtrace.
  python3 scripts/avg_bench.py             run on the bench
  python3 scripts/avg_bench.py --selftest  the maths, no hardware
"""
import math
import os
import re
import statistics
import sys
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from exp22_stability import fresh_frame, grab_frame, load_rates  # noqa: E402
from trig_pos_bench import fit, own_design, phase_err  # noqa: E402


def parse(text):
    """One `fpga scope measure 1` line -> dict of ints ('-' becomes None)."""
    d = {k: (None if v == "-" else int(v)) for k, v in re.findall(r"(\w+)=(-|\d+)", text)}
    return d if "Vrms1_uV" in d and "avg" in d else None


def selftest():
    good = "M  0 pp1=3 ppr1=2 Vpp1_uV=99000 Vrms1_uV=35100 duty1_pm=0 f1_mHz=- clip1=0 clip2=0 peak=0 avg=1"
    bad = (parse(good) or {}).get("Vrms1_uV") != 35100 or parse(good)["f1_mHz"] is not None or parse("M 0 pp1=3")
    n, w = np.arange(1024) - 512, 2 * math.pi * 101.0 / 12500.0
    rng = np.random.default_rng(2)
    small = np.round(100.2 + 2.3 * np.sin(w * n) + rng.normal(0, 0.05, 1024))     # 8-bit steps, 4.6 counts high
    bad = bad or abs(phase_err(fit(small, 101.0, 12500.0, 512)[2], 0.0, 101.0, 12500.0)) > 2.0
    bad = bad or abs(phase_err(fit(small, 101.0, 12500.0, 522)[2], 0.0, 101.0, 12500.0)) < 5.0   # must notice 10
    print("selftest:", "FAILED" if bad else "passed")
    return int(bool(bad))


def main():
    from bench import JDS6600, Scope
    sc, j, res, fs_of = Scope(), JDS6600("/dev/ttyUSB0"), [], load_rates()
    ok, reply = own_design(sc)
    if not ok:
        print("The FPGA is not running our design, so nothing was measured:\n  %s" % reply)
        return 2

    def rec(name, ok, detail=""):
        res.append(bool(ok))
        print("  %s %-46s %s" % ("PASS" if ok else "FAIL", name, detail), flush=True)

    def acquire(m):
        t = sc.cmd("fpga scope acquire " + m)
        return "asked %s, FPGA %s" % (m, m) in t, t.strip()

    def rms(m, code, n=5):
        """Median Vrms in mV over n fresh records taken in mode m."""
        ok, t = acquire(m)
        if not ok:
            raise RuntimeError("mode not taken: " + t)
        out, wait = [], 6.0 + 4096 / fs_of[code]
        for i in range(n):
            fresh_frame(sc, commits=3 if i == 0 else 1, timeout=wait)
            d = parse(sc.cmd("fpga scope measure 1"))
            if d is None or d["avg"] != (m == "average") or d["Vrms1_uV"] is None:
                raise RuntimeError("no measurement in mode %s: %s" % (m, d))
            out.append(d["Vrms1_uV"] / 1000.0)
        return statistics.median(out)

    try:
        print(sc.cmd("version").strip())
        sc.cmd("mode scope"); sc.cmd("fpga scope edge rising"); sc.cmd("fpga scope hpos 125")
        sc.trigger_mode("auto"); sc.trigger_level(0); sc.vdiv(1, 5); sc.timebase(0x10)
        j.waveform("sine", 1); j.offset(0, 1); j.duty(50, 1)
        for m in ("peak", "average", "normal", "average"):
            ok, t = acquire(m); rec("mode " + m, ok, t.splitlines()[-1])

        # 1. Noise with the generator off, at every calibrated timebase
        j.output(False, False); time.sleep(0.5)
        for code in (0x0D, 0x0E, 0x0F, 0x10, 0x11, 0x12):
            sc.timebase(code); p, a = rms("normal", code, 3), rms("average", code, 3)
            rec("quiet input at 0x%02X" % code, a < p / 2, "%.2f mV plain, %.2f mV averaged (%.0fx lower)" % (p, a, p / max(a, 0.01)))

        # 2. A slow sine keeps its size
        j.output(True, False)
        for code in (0x0D, 0x10, 0x12):
            sc.timebase(code); j.freq(round(fs_of[code] / 200), 1); j.amp(2.0, 1); time.sleep(0.5)
            p, a = rms("normal", code, 3), rms("average", code, 3)
            rec("2 V sine at 0x%02X" % code, abs(a / p - 1) < 0.02, "%.1f mV plain, %.1f mV averaged" % (p, a))

        # 3. A small sine, then one about one count high (range 7, ~88 mV per count).
        # The ADC's steps are not equally wide, so at one count the reading depends
        # on where the signal sits (26 to 45 mV, 2026-12-18); the mean over a few
        # positions is what must be right.
        want = 100 / (2 * math.sqrt(2))
        sc.timebase(0x10); sc.vdiv(1, 5); j.freq(50, 1); j.amp(0.1, 1); time.sleep(0.5)
        a = rms("average", 0x10)
        rec("100 mV sine, 5 counts high", abs(a / want - 1) < 0.08, "%.1f mV averaged, want %.1f" % (a, want))
        sc.vdiv(1, 7); p, a = [], []
        for o in (0.0, 0.04, 0.08, 0.12, 0.16, 0.2):
            j.offset(o, 1); time.sleep(0.5); p.append(rms("normal", 0x10, 3)); a.append(rms("average", 0x10, 3))
        j.offset(0, 1)
        rec("100 mV sine, one count high, 6 positions", abs(statistics.mean(a) / want - 1) < 0.15,
            "%.1f mV averaged (%.0f to %.0f), want %.1f" % (statistics.mean(a), min(a), max(a), want))
        rec("... where the plain mode is further off", abs(statistics.mean(p) - want) > 2 * abs(statistics.mean(a) - want),
            "%.1f mV plain (%.0f to %.0f)" % (statistics.mean(p), min(p), max(p)))

        # 4. A tone far above the sample rate: an alias without averaging
        sc.vdiv(1, 5); j.amp(2.0, 1); f = 8 * fs_of[0x10] + 195; j.freq(round(f), 1); time.sleep(0.5)
        p, a = rms("normal", 0x10), rms("average", 0x10)
        rec("%.0f Hz sampled at 12.5 kS/s" % f, p > 400 and a < p * 0.2, "%.0f mV plain (an alias), %.0f mV averaged" % (p, a))

        # 5. NORMAL trigger on a sine about as high as the plain mode's hysteresis
        f = 101.0; j.freq(f, 1); j.amp(0.1, 1); time.sleep(0.5); acquire("average")
        # The middle of the swing, not the mean: the three levels below must lie
        # inside the signal, and at 5 counts tall the two round to different
        # levels (rc4 bench 2026-12-30: mean 130.2 picked a level on the minimum,
        # 128..133 swing; the middle, 130.5, picks three that all trigger).
        x = np.asarray(fresh_frame(sc, commits=3)["ch1"], float)
        mid = (float(x.min()) + float(x.max())) / 2.0
        # Where a level fires, from the command's reply (`exactly N/16`: the
        # comparator fires at N/16 - 28 records), not from a map kept here: the
        # map moved with #199 (level 0 is 0 V, code 156) and this line went stale.
        def fires_at(n):
            t = sc.trigger_level(n)
            m = re.search(r"exactly (\d+)/16", t)
            code = int(m.group(1)) / 16.0 if m else int(re.search(r"code 0x([0-9A-Fa-f]+)", t).group(1), 16)
            return code - 28
        z = fires_at(0); step = (fires_at(10) - z) / 10.0
        lvl = round((mid - z) / step)

        def lock(m, level):
            """Records in 2 s, all on the rising edge?, spread of the phase in samples."""
            acquire(m); sc.trigger_level(level); sc.trigger_mode("normal"); time.sleep(0.5)
            g = grab_frame(sc)["gen"]; time.sleep(2.0); n = (grab_frame(sc)["gen"] - g) // 2
            if n < 5:
                return n, False, 999.0
            ps = []
            for _ in range(8):
                fr = fresh_frame(sc, commits=1); ps.append(fit(fr["ch1"], f, 12500.0, fr["off"] + fr["tx"]))
            e = [phase_err(x[2], ps[0][2], f, 12500.0) for x in ps]
            return n, all(x[1] > 0 for x in ps), max(e) - min(e)

        show = lambda r: "  ".join("%d rec/%s" % (n, "%.1f smp" % s if s < 999 else "-") for n, _, s in r)
        good = lambda r: sum(n >= 5 and up and s < 4 for n, up, s in r)
        a = [lock("average", lvl + d) for d in (-1, 0, 1)]
        p = [lock("normal", lvl + d) for d in (-1, 0, 1)]
        rec("100 mV triggers steadily at 3 levels", good(a) == 3, show(a))
        rec("... which the plain mode cannot", good(p) < 3, show(p))
        acquire("average"); sc.trigger_level(lvl)
        sc.cmd("fpga scope edge falling"); fr = fresh_frame(sc, commits=3)
        rec("... and on the falling edge", fit(fr["ch1"], f, 12500.0, fr["off"] + fr["tx"])[1] < 0)
        sc.cmd("fpga scope edge rising")
        fr = fresh_frame(sc, commits=3); ref = fit(fr["ch1"], f, 12500.0, fr["off"] + fr["tx"])[2]
        sc.cmd("fpga scope hpos -1120"); fr = fresh_frame(sc, commits=3, timeout=10.0)
        phase = phase_err(fit(fr["ch1"], f, 12500.0, fr["off"] + fr["tx"])[2], ref, f, 12500.0)
        rec("... with the trigger off the screen", fr["tx"] == -1120 and abs(phase) < 4, "off by %+.1f samples" % phase)
        sc.cmd("fpga scope hpos 125"); acquire("normal")
        sc.trigger_mode("auto"); sc.trigger_level(0)
        fresh_frame(sc, commits=3); d = parse(sc.cmd("fpga scope measure 1"))
        rec("back to normal", d is not None and d["avg"] == 0)
    finally:
        sc.cmd("fpga scope acquire normal"); sc.cmd("fpga scope hpos 125"); sc.cmd("fpga scope edge rising")
        sc.vdiv(1, 5); sc.timebase(0x10); sc.trigger_level(0); sc.trigger_mode("auto"); j.output(False, False)
    print("%d/%d" % (sum(res), len(res)))
    return 0 if all(res) else 1


if __name__ == "__main__":
    sys.exit(selftest() if "--selftest" in sys.argv else main())
