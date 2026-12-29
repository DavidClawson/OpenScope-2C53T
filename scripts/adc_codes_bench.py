#!/usr/bin/env python3
"""Does the converter leave codes out at 125 MS/s? (#173, EXP-106)

A triangle that overdrives the screen visits every ADC code equally often, so a
code that comes far less often than its neighbours is one the converter skips.
The same at 12.5 MS/s, where the converters are clocked ten times slower, tells
a speed fault from a fault that is always there.

Setup: JDS6600 CH1 -> scope CH1 and CH2 -> CH2, guest-ownfpga-coldtrace.
  python3 scripts/adc_codes_bench.py [--records 150] [--out hist.json]
  python3 scripts/adc_codes_bench.py --selftest     the maths, no hardware
"""
import argparse
import json
import os
import sys
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

OFFSET = 28                  # a record holds ADC code - 28
LO, HI = OFFSET + 4, 251     # codes judged: clear of both rails
MISSING = 0.3                # of what its neighbours get. Fixed before the first run
ENOUGH = 60                  # readings the neighbours need, or the code isn't judged
# Range 5: at range 7 (the first version) 12 Vpp covers ~135 codes and CH1 sits low; 5 covers
# all 220 on both channels (unit #1, 2026-12-29).
RATES = ((0x07, "12.5 MS/s"), (0x04, "125 MS/s"))


def missing(h):
    """(codes that come under MISSING of their neighbours, codes judged)."""
    out, judged = {}, 0
    for c in range(LO, HI + 1):
        near = float(np.median(np.r_[h[c - 4:c], h[c + 1:c + 5]]))
        if near >= ENOUGH:
            judged += 1
            if h[c] < MISSING * near:
                out[c] = round(float(h[c]) / near, 2)
    return out, judged


def hist(records):
    return np.bincount(np.concatenate(records).astype(int) + OFFSET, minlength=256)


def selftest():
    rng, t, bad = np.random.default_rng(5), np.arange(1024), []

    def run(dead=(), n=60):
        rs = []
        for _ in range(n):
            p = (t * 0.97 / 1024 + 0.25 + rng.normal(0, 0.0005)) % 1
            code = np.round(140 + 128 * (4 * np.abs(p - 0.5) - 1) + rng.normal(0, 0.6, 1024)).astype(int)
            for d in dead:
                code[(code == d) & (rng.random(1024) < 0.9)] += 1
            rs.append(np.clip(code, OFFSET, 255) - OFFSET)
        return missing(hist(rs))

    clean = [run() for _ in range(20)]
    if any(m for m, _ in clean) or min(j for _, j in clean) < HI - LO + 1:
        bad.append("clean converter: %s" % clean[0][0])
    dead = (0x2F, 0x7F, 0x98, 0xE0)
    if any(set(run(dead)[0]) != set(dead) for _ in range(20)):
        bad.append("planted missing codes not found exactly")
    if run(n=3)[1]:
        bad.append("judged codes on too few readings")
    print("selftest:", "FAILED " + "; ".join(bad) if bad else "passed")
    return int(bool(bad))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--records", type=int, default=150)   # 60 left ~30 codes unjudged at range 5 (EXP-106)
    ap.add_argument("--out")
    ap.add_argument("--scope", default="/dev/ttyACM0")
    ap.add_argument("--jds", default="/dev/ttyUSB0")
    ap.add_argument("--selftest", action="store_true")
    a = ap.parse_args()
    if a.selftest:
        return selftest()
    from bench import JDS6600, Scope
    from exp22_stability import fresh_frame, load_rates
    from trig_pos_bench import own_design
    sc, j, fs = Scope(a.scope), JDS6600(a.jds), load_rates()
    ok, reply = own_design(sc)
    if not ok:
        print("VOID: the FPGA is not running our design:\n  %s" % reply)
        return 2
    print(sc.cmd("version").strip())
    found, saved, void = {}, {}, False
    try:
        for c in ("mode scope", "fpga scope edge rising", "fpga scope hpos 160", "fpga scope acquire normal"):
            sc.cmd(c)
        sc.trigger_mode("auto"); sc.trigger_level(0)
        for ch in (1, 2):
            sc.vdiv(ch, 5); j.waveform("triangle", ch); j.offset(0, ch); j.amp(12.0, ch)
        j.output(True, True)
        for code, name in RATES:
            f = round(0.97 * fs[code] / 1024)            # just under one period a record
            j.freq(f, 1); j.freq(f, 2); sc.timebase(code); time.sleep(0.5)
            fr = [fresh_frame(sc, commits=3 if i == 0 else 1) for i in range(a.records)]
            for ch in ("ch1", "ch2"):
                h = hist([x[ch] for x in fr]); saved["%s %s" % (name, ch)] = h.tolist()
                m, judged = missing(h); found[code, ch] = m
                full = judged >= 0.95 * (HI - LO + 1)
                void |= not full
                print("  %-9s %s: %d of %d codes judged, about %d readings each; missing: %s%s" % (
                    name, ch.upper(), judged, HI - LO + 1, np.median(h[LO:HI + 1]),
                    ", ".join("0x%02X (x%.2f)" % kv for kv in m.items()) or "none",
                    "" if full else "   VOID: signal doesn't cover the screen, or too few records"))
    finally:
        j.output(False, False); sc.timebase(0x10); sc.vdiv(1, 5); sc.vdiv(2, 5)
        if a.out:
            json.dump(saved, open(a.out, "w"))
    if void:
        print("VOID")
        return 2
    for ch in ("ch1", "ch2"):
        slow, fast = set(found[0x07, ch]), set(found[0x04, ch])
        print("%s: only at 125 MS/s: %s; at both rates: %s" % (ch.upper(),
              " ".join("0x%02X" % c for c in sorted(fast - slow)) or "none",
              " ".join("0x%02X" % c for c in sorted(fast & slow)) or "none"))
    return int(any(found.values()))


if __name__ == "__main__":
    sys.exit(main())
