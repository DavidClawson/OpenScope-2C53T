#!/usr/bin/env python3
"""Does the CH1/CH2 input routing (PC1/PC2) follow the channel keys?

sbarisic, #28 (2026-12-21): with scope mode entered while CH2 was off, CH1 is
routed into both converters, and switching CH2 on with its key left it there,
so CH2 showed CH1's signal until scope mode was entered again.

Bench: JDS6600 CH1 -> scope CH1 (a 1 kHz sine), generator CH2 output OFF, so
the scope's CH2 buffer is flat unless CH1 is routed into it.

Control (must show the fault, or the check is VOID): scope mode entered with
CH2 off routes CH1 into both, so CH2's buffer carries CH1's sine. Then CH2 on
by its key must give CH2 its own (flat) input, and so on.

Usage: ch2_routing_check.py [--scope-port /dev/ttyACM0] [--jds-port /dev/ttyUSB0]
"""
import argparse
import sys
import time

import numpy as np

sys.path.insert(0, __file__.rsplit("/", 1)[0])
from bench import Scope, JDS6600          # noqa: E402
from exp22_stability import grab_frame    # noqa: E402

SIGNAL = 40     # counts: CH1's sine spans ~74 here, a flat input 2-3


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--scope-port", default="/dev/ttyACM0")
    ap.add_argument("--jds-port", default="/dev/ttyUSB0")
    a = ap.parse_args()
    sc, j = Scope(a.scope_port), JDS6600(a.jds_port)
    res = []

    def state(tag):
        t = sc.cmd("status", timeout=8.0)
        route = t.split("channel routing:")[1].splitlines()[0].strip() if "channel routing:" in t else "?"
        time.sleep(0.8)
        fr = grab_frame(sc)
        s1 = float(np.ptp(np.asarray(fr["ch1"], float)))
        s2 = float(np.ptp(np.asarray(fr["ch2"], float)))
        print("  %-38s CH1 span %3.0f  CH2 span %3.0f  | %s" % (tag, s1, s2, route), flush=True)
        return s1, s2, route

    def rec(name, ok, detail=""):
        res.append(bool(ok))
        print("%s %-52s %s" % ("PASS" if ok else "FAIL", name, detail), flush=True)

    def key(name):
        sc.cmd("btn " + name)
        time.sleep(0.6)

    def reenter():
        sc.cmd("mode meter"); time.sleep(3)
        sc.cmd("mode scope"); time.sleep(2)

    try:
        print(next((l for l in sc.cmd("version").splitlines() if "Build" in l), "Build: ?").strip())
        j.waveform("sine", 1); j.amp(1.4, 1); j.offset(0, 1); j.freq(1000, 1); j.output(True, False)
        sc.cmd("mode scope"); time.sleep(1)
        sc.vdiv(1, 5); sc.vdiv(2, 5)    # a 1.4 V sine spans ~74 counts there
        sc.timebase(0x0D); sc.trigger_mode("auto"); sc.trigger_level(0); time.sleep(1.5)

        s1, s2, r = state("both on")
        if s2 >= SIGNAL:        # CH2 was off at boot: put both on first
            key("ch2"); reenter(); s1, s2, r = state("both on, after CH2 key + re-entry")
        rec("start: CH1 sees the sine, CH2 is flat", s1 >= SIGNAL and s2 < SIGNAL / 4, r)

        key("ch2"); key("ch2")          # select, then off (its menu is open)
        reenter()
        s1, s2, r = state("CONTROL: scope entered with CH2 off")
        rec("control: CH1 routed into both (the detector sees it)", s2 >= SIGNAL and "CH1 into both" in r, r)

        key("ch2")                      # off -> on
        s1, s2, r = state("CH2 on by its key")
        rec("CH2 on by key: CH2 gets its own input", s2 < SIGNAL / 4 and "each on their own" in r, r)

        key("ch1"); key("ch1")          # select CH1, then off
        s1, s2, r = state("CH1 off by its key")
        rec("CH1 off by key: CH2 into both", "CH2 into both" in r and s1 < SIGNAL / 4, r)

        key("ch1")                      # CH1 on again
        s1, s2, r = state("CH1 on by its key")
        rec("CH1 on by key: each on its own again", s1 >= SIGNAL and s2 < SIGNAL / 4 and "each on their own" in r, r)

        reenter()
        s1, s2, r = state("scope re-entered, both on")
        rec("re-entry keeps it", s1 >= SIGNAL and s2 < SIGNAL / 4 and "each on their own" in r, r)
    finally:
        # Switching CH1 off moves the trigger to CH2 (U01), and it stays there
        # when CH1 comes back: put CH1 back, or the next suite never triggers.
        sc.cmd("fpga scope source 1")
        j.output(False, False)
        sc.timebase(0x10)
    print("%d/%d passed" % (sum(res), len(res)))
    return 0 if all(res) and len(res) == 6 else 1


if __name__ == "__main__":
    sys.exit(main())
