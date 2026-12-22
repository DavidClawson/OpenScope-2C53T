#!/usr/bin/env python3
"""Trigger levels between two ADC codes, on our own FPGA design while averaging.

The scope reports the two samples either side of its trigger, so each check
asks whether the level it was given really lies between them.

Setup: JDS6600 CH1 -> scope CH1, guest-ownfpga-coldtrace.
  python3 scripts/trig_level_bench.py
"""
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from trig_pos_bench import own_design  # noqa: E402


def main():
    from bench import JDS6600, Scope
    sc, j, res = Scope(), JDS6600("/dev/ttyUSB0"), []
    ok, reply = own_design(sc)
    if not ok:
        print("The FPGA is not running our design, so nothing was measured:\n  %s" % reply)
        return 2

    def rec(name, ok, detail=""):
        res.append(bool(ok))
        print("  %s %-48s %s" % ("PASS" if ok else "FAIL", name, detail), flush=True)

    def read():
        """(level in 1/16 codes, record number, sample before, sample at the trigger in 1/256 codes)"""
        t = sc.cmd("fpga scope level")
        q = int(re.search(r"exactly (\d+)/16", t).group(1))
        m = re.search(r"record (\d+): (-?\d+) -> (-?\d+) /256", t)
        return (q,) + (tuple(int(x) for x in m.groups()) if m else (None, None, None))

    def pairs(q4, n, limit=4.0):
        """n triggered records taken wholly at level q4 -> [(before, at)]"""
        sc.cmd("fpga scope level x16 %d" % q4)
        g0, out, t0 = read()[1], [], time.time()
        while len(out) < n and time.time() - t0 < limit:
            q, g, a, b = read()
            if q != q4:
                raise RuntimeError("level reads back as %d, not %d" % (q, q4))
            if g is not None and g0 is not None and g >= g0 + 6 and (not out or g != last):
                out.append((a, b)); last = g
        return out

    between = lambda p, q4, up: p[0] < q4 * 16 <= p[1] if up else p[1] < q4 * 16 <= p[0]
    softkeys = re.search(r"softkeys: (\w+)", sc.cmd("ui softkeys")).group(1).lower()
    try:
        sc.cmd("mode scope"); sc.cmd("ui softkeys always"); sc.cmd("fpga scope hpos 160"); sc.cmd("fpga scope edge rising")
        sc.trigger_mode("auto"); sc.trigger_level(0); sc.vdiv(1, 5); sc.timebase(0x10)

        # 1. What one press does
        for mode, want in (("normal", 16), ("average", 2)):
            sc.cmd("fpga scope acquire " + mode); sc.scope_main_bar(); sc.cmd("btn trigger"); time.sleep(0.6)
            q = [read()[0]]
            for k in ("up", "up", "down"):
                sc.cmd("btn " + k); time.sleep(0.7); q.append(read()[0])
            d = [b - a for a, b in zip(q, q[1:])]
            rec("%s: a press moves it %d/16 of a code" % (mode, want), d == [want, want, -want], str(d))
            sc.scope_main_bar()

        # 2. A slow 100 mV sine, under 1/16 code per sample: 12 levels 3/16 apart, both edges
        j.waveform("sine", 1); j.offset(0, 1); j.freq(17, 1); j.amp(0.1, 1); j.output(True, False); time.sleep(0.8)
        sc.scope_main_bar(); sc.cmd("btn trigger"); time.sleep(0.5); sc.cmd("btn trigger"); time.sleep(0.5)     # 50%
        mid = read()[0]; sc.scope_main_bar()
        sc.trigger_mode("normal")
        levels = [mid - 17 + 3 * i for i in range(12)]
        for edge in ("rising", "falling"):
            sc.cmd("fpga scope edge " + edge)
            hit = seen = whole = 0
            for q in levels:
                p = pairs(q, 3); seen += len(p)
                hit += sum(between(x, q, edge == "rising") for x in p)
                whole += sum(between(x, (q + 8) & ~15, edge == "rising") for x in p if (q & 15) not in (0, 1, 15))
            rec("100 mV sine, %s: fires at the level" % edge, seen == hit == 36, "%d of %d records" % (hit, seen))
            rec("... and not at the nearest whole code", whole <= 3, "%d records" % whole)
        sc.cmd("fpga scope edge rising")

        # 3. A sine about one code high: 50% finds it and NORMAL runs on it
        j.freq(50, 1); j.amp(0.03, 1); time.sleep(0.8); sc.trigger_mode("auto"); time.sleep(1.0)
        sc.scope_main_bar(); sc.cmd("btn trigger"); time.sleep(0.5); sc.cmd("btn trigger"); time.sleep(0.5)
        q = read()[0]; sc.scope_main_bar(); sc.trigger_mode("normal")
        p = pairs(q, 10)
        rec("30 mV sine: 50%, then NORMAL", len(p) == 10 and all(between(x, q, True) for x in p), "%d records at %.2f" % (len(p), q / 16))
        sc.cmd("fpga scope acquire normal"); p = pairs(q, 10)
        rec("... which plain samples can't do", len(p) < 10, "%d records" % len(p))
        sc.cmd("fpga scope acquire average")
        j.output(False, False); time.sleep(0.5); pairs(q + 24, 1, 2.0); g = read()[1]; time.sleep(3.0)
        rec("no signal: no captures 1.5 codes away", read()[1] == g)
    finally:
        sc.cmd("fpga scope acquire normal"); sc.cmd("fpga scope edge rising"); sc.trigger_mode("auto"); sc.trigger_level(0)
        sc.vdiv(1, 5); sc.timebase(0x10); sc.scope_main_bar()
        sc.cmd("ui softkeys " + ("auto" if softkeys.startswith("auto") else softkeys)); j.output(False, False)
    print("%d/%d" % (sum(res), len(res)))
    return 0 if all(res) else 1


if __name__ == "__main__":
    sys.exit(main())
