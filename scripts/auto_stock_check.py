#!/usr/bin/env python3
"""What does AUTO show without a trigger when the FPGA runs STOCK's design?

scripts/auto_bench.py asks this of our own design, which finishes a record on
request. Stock's has no such request: until 2026-12-19 AUTO showed the memory
the FPGA is still writing. Firmware with `fpga autoseek` (acq_seek.h) shows whole
records instead. With it, this is a pass/fail test, and first turns the fix off
to see the fault; without it, it only measures.

Two faults look alike on the screen, so they are counted apart:
  break   the phase of the sine jumps inside the record as drawn
  pieces  continuous stretches when the record is read as a ring. 1: whole, only
          started at the wrong place, which sorting can undo. 2 or more: torn.

Controls, at every rate: NORMAL with the level on the signal must give whole
records, and AUTO off the level must move with no strobe from the user's level.
A rate where one fails is VOID, not a result.

Setup: JDS6600 CH1 and CH2 -> scope CH1 and CH2, either way round, an image with
stock's design (guest-coldtrace or guest-coldtrace-meter).
  python3 scripts/auto_stock_check.py [--out records.npz] [--codes 04,10,14]
  python3 scripts/auto_stock_check.py --selftest   the detector, no hardware
"""
import argparse
import os
import re
import sys
import time

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from auto_bench import CODES, CYCLE, OFF  # noqa: E402
from exp22_stability import fresh_frame, grab_frame, internal_breaks, load_rates, tear_clusters  # noqa: E402
from trig_pos_bench import own_design  # noqa: E402

WILD = 8                               # counts outside the triggered signal's range


def look_at(v, f, fs):
    """(breaks as drawn, pieces as a ring) of one record."""
    v = np.asarray(v, float)
    return internal_breaks(v, fs, f), max(1, tear_clusters(v, f, fs)[0])


def selftest():
    rng, bad = np.random.default_rng(5), []

    def check(name, ok):
        print("  %s %s" % ("PASS" if ok else "FAIL", name))
        bad.extend([] if ok else [name])

    def record(cuts):
        """A sine stored from a random start; each cut starts a later stretch."""
        t, at = np.arange(1024.0), 0
        for c in cuts:
            at += rng.uniform(8, CYCLE - 8)
            t[c:] = np.arange(c, 1024) + at
        return np.round(112 + 38 * np.sin(2 * np.pi / CYCLE * (t + rng.uniform(0, 1000))) + rng.normal(0, .6, 1024))

    whole = [look_at(record([]), 1 / CYCLE, 1.0) for _ in range(200)]
    check("200 whole records: no break, one piece", all(x == (0, 1) for x in whole))
    turned = [look_at(np.roll(record([]), int(rng.integers(100, 924))), 1 / CYCLE, 1.0) for _ in range(200)]
    check("200 turned records: one break, one piece", all(x == (1, 1) for x in turned))
    torn = [look_at(record([int(rng.integers(120, 450)), int(rng.integers(570, 900))]), 1 / CYCLE, 1.0) for _ in range(200)]
    check("200 torn records: two pieces or more in 95%% (%d)" % sum(p >= 2 for _, p in torn), sum(p >= 2 for _, p in torn) >= 190)

    # Records of stock's design from unit #1 (EXP-94): 400 Hz at 12.5 kS/s and up.
    base = os.path.join(HERE, "..", "reverse_engineering", "captures", "exp94")
    for path, fs in (("records.npz", 12500.0), ("tb0F/records.npz", 25000.0), ("tb0E/records.npz", 50000.0)):
        d, f = np.load(os.path.join(base, path)), 400.0 * fs / 12500.0
        on = [look_at(v, f, fs) for v in d["strobed"]]
        off = [look_at(v, f, fs) for v in d["freerun"]]
        check("EXP-94, %g kS/s: %d triggered records whole, %d of %d others broken, none torn"
              % (fs / 1e3, len(on), sum(b > 0 for b, _ in off), len(off)),
              all(x == (0, 1) for x in on) and sum(b > 0 for b, _ in off) >= 0.8 * len(off) and all(p == 1 for _, p in off))
    print("selftest: %s" % ("FAILED" if bad else "passed"))
    return len(bad)


def main(out=None, codes=CODES):
    from bench import BenchError, JDS6600, Scope
    sc, j, fs_of, saved, void, res = Scope(), JDS6600("/dev/ttyUSB0"), load_rates(), {}, [], []
    ours, reply = own_design(sc)
    if ours:
        print("The FPGA runs our own design; use auto_bench.py. Nothing was measured.")
        return 2
    print(reply)

    def counts():
        """(strobes, records made by aiming, records shown) so far."""
        t = sc.cmd("status", timeout=8.0)
        return tuple(int(re.search(x, t).group(1)) for x in
                     (r"PC0 edges: (\d+)", r"made on request \(AUTO, no trigger\): (\d+)", r"SPI3 OK: (\d+)"))

    def since(a):
        b = counts()
        return b[0] - a[0], b[1] - a[1], (b[2] - a[2]) % 65536

    def rec(name, ok, detail=""):
        res.append(bool(ok))
        print("  %s %-44s %s" % ("PASS" if ok else "FAIL", name, detail), flush=True)

    def records(code, n):
        """n fresh records of both channels, and the strobes from the user's level meanwhile."""
        wait = 12 + 8 * 1024 / fs_of[code]
        fresh_frame(sc, 3, wait)                         # past anything from the old setting
        a = counts()
        r = [fresh_frame(sc, 1, wait) for _ in range(n)]
        s, aimed, _ = since(a)
        return r, s - aimed

    def describe(r, f, fs, low, high):
        x = [look_at(fr[c], f, fs) for fr in r for c in ("ch1", "ch2")]
        wild = [sum(v < low[c] - WILD or v > high[c] + WILD for v in fr[c]) for fr in r for c in ("ch1", "ch2")]
        return dict(breaks=np.mean([b for b, _ in x]), broken=np.mean([b > 0 for b, _ in x]),
                    pieces=max(p for _, p in x), torn=np.mean([p > 1 for _, p in x]), wild=np.mean(wild))

    try:
        print(sc.cmd("version").strip())
        sc.cmd("mode scope"); sc.cmd("fpga scope edge rising"); sc.cmd("fpga scope hpos 160"); sc.trigger_mode("auto")
        for c in (1, 2):
            j.waveform("sine", c); j.offset(0, c); j.amp(1.4, c); j.freq(round(125000 / CYCLE, 2), c); sc.vdiv(c, 5)
        j.output(True, True); sc.timebase(0x0D); sc.trigger_level(OFF)
        fr = fresh_frame(sc, 4, 12)
        for c in ("ch1", "ch2"):
            v = np.asarray(fr[c], float)
            print("%s: %d to %d counts" % (c.upper(), v.min(), v.max()))
            if not 50 < v.max() - v.min() < 110:
                print("%s does not show the generator's 1.4 V sine. Check the cable. Nothing was measured." % c.upper())
                return 2
        v = np.asarray(fr["ch1"], float)
        on_level = int(round(((v.min() + v.max()) / 2 - 100) * 168 / 256))
        print("trigger level %d on the signal, %d off it" % (on_level, OFF))
        seek = "seek ON" in sc.cmd("fpga autoseek on")

        def off_level(code, n=6):
            """(records with a break, records) with the level off the signal."""
            f = round(fs_of[code] / CYCLE, 2 if fs_of[code] < 1e6 else 0)
            for c in (1, 2):
                j.freq(f, c)
            sc.timebase(code); sc.trigger_level(OFF)
            x = [look_at(fr[c], f, fs_of[code])[0] for fr in records(code, n)[0] for c in ("ch1", "ch2")
                 if np.ptp(np.asarray(fr[c], float)[1:]) > 20]
            return sum(b > 0 for b in x), len(x)

        if seek:
            sc.cmd("fpga autoseek off")
            for code in (0x04, 0x0F, 0x12):
                b, n = off_level(code); rec("control: %02X with the fix off shows the fault" % code, b >= n / 2, "%d of %d broken" % (b, n))
            sc.cmd("fpga autoseek on")
        print("code       rate | NORMAL, on the level | AUTO, on the level        | AUTO, off the level")
        for code in codes:
            fs, n = fs_of[code], 6 if fs_of[code] > 4000 else 3
            f = round(fs / CYCLE, 2 if fs < 1e6 else 0)
            for c in (1, 2):
                j.freq(f, c)
            sc.timebase(code)
            # Firmware before 2026-12-20 slept a whole fill here and refused a level
            # meanwhile (2.1 s at 14).
            time.sleep(1.2 * 1024 / fs)
            try:
                sc.trigger_level(on_level); sc.trigger_mode("normal"); ref, s_ref = records(code, n)
                sc.trigger_mode("auto"); on, s_on = records(code, n)
                sc.trigger_level(OFF); off, s_off = records(code, n)
            except BenchError as e:
                void.append(code); sc.trigger_mode("auto")
                print("%02X %9g kS/s | VOID: %s" % (code, fs / 1e3, e), flush=True)
                continue
            # The triggered records say where the signal ends; the 8-bit codes of one
            # channel sit apart from the other's.
            low = {c: min(min(r[c]) for r in ref) for c in ("ch1", "ch2")}
            high = {c: max(max(r[c]) for r in ref) for c in ("ch1", "ch2")}
            a, b, d = (describe(r, f, fs, low, high) for r in (ref, on, off))
            # At 05 stock's design leaves 64-sample blocks of old data in some
            # triggered records: 3 of 40 in NORMAL, 11 of 40 in AUTO with the
            # fix off, none in 240 at 04 and 06 (unit #1, 2026-12-20). So NORMAL
            # there is not always one piece either.
            most = 0.5 if code == 0x05 else 0
            # Two counters read a moment apart from the strobes: one either way.
            ok = (a["pieces"] == 1 or most) and s_ref >= n and abs(s_off) <= (1 if seek else 0)
            void += [] if ok else [code]
            print("%02X %9g kS/s | breaks %4.1f, torn %3d%% | breaks %4.1f, torn %3d%%, %2d tr | breaks %4.1f in %3d%%, torn %3d%%, up to %2d pieces, %4.0f wild samples%s"
                  % (code, fs / 1e3, a["breaks"], 100 * a["torn"], b["breaks"], 100 * b["torn"], s_on,
                     d["breaks"], 100 * d["broken"], 100 * d["torn"], d["pieces"], d["wild"],
                     "" if ok else "   VOID: %d strobes on, %d off" % (s_ref, s_off)), flush=True)
            if seek:
                # At 14 the FPGA triggers every 2.3 s, and AUTO on the level shows the
                # memory in between, which can still hold part of the last record:
                # 5 of 25 broken with the fix, 5 of 30 without (2026-12-20). Not this
                # fix's to judge; reported only.
                judged = (a, d) if code == 0x14 else (a, b, d)
                rec("%02X whole on and off the level" % code, ok and max(x["broken"] for x in judged) <= most,
                    "some old blocks are known here" if most else
                    "AUTO on the level not judged: %.0f%% broken" % (100 * b["broken"]) if code == 0x14 else "")
            for name, r in (("normal", ref), ("on", on), ("off", off)):
                for c in ("ch1", "ch2"):
                    saved["%02X_%s_%s" % (code, name, c)] = np.array([x[c] for x in r], np.uint8)
            if out:                                      # after each rate: a lost link keeps the rest
                np.savez_compressed(out, **saved)
        if seek:
            behaviour(sc, j, rec, off_level, counts, since, on_level)
    finally:
        sc.cmd("fpga autoseek on"); sc.trigger_mode("auto")
        for c in (1, 2):
            j.amp(1.0, c); j.freq(1000, c); sc.vdiv(c, 5)
        j.output(False, False); sc.trigger_level(0); sc.timebase(0x10)
    print("controls held at %d of %d rates%s" % (len(codes) - len(void), len(codes),
          "; VOID: " + " ".join("%02X" % c for c in void) if void else ""))
    if res:
        print("%d/%d passed" % (sum(res), len(res)))
    return 1 if void or not all(res) else 0


def behaviour(sc, j, rec, off_level, counts, since, on_level):
    """What aiming the FPGA's level could break."""
    def freq(f):
        for c in (1, 2):
            j.freq(f, c)

    def shown(seconds=5.0):
        a, t = counts(), time.time()
        time.sleep(seconds)
        s, aimed, n = since(a)
        return n / (time.time() - t), aimed

    sc.trigger_mode("auto")
    for code, least in ((0x04, 2.5), (0x0D, 2.5), (0x10, 1.8), (0x12, 20.0)):
        off_level(code, 1); x, _ = shown()
        rec("%02X keeps moving" % code, x >= least, "%.1f records a second, at least %.1f" % (x, least))

    # A record aimed for in AUTO must not reach NORMAL or SINGLE.
    for code in (0x10, 0x0D):
        for mode in ("normal", "single"):
            worst = 0
            for k in range(8):
                sc.trigger_mode("auto"); off_level(code, 1); time.sleep(0.045 * k)
                sc.trigger_mode(mode); a = grab_frame(sc)["gen"]; time.sleep(1.0)
                worst = max(worst, (grab_frame(sc)["gen"] - a) // 2)
            rec("%02X: %s after AUTO holds" % (code, mode.upper()), worst == 0, "%d records came without a trigger" % worst)
    a = counts(); sc.trigger_level(on_level); time.sleep(2.0); g = grab_frame(sc)["gen"]; time.sleep(1.0)
    s, aimed, n = since(a)
    rec("... and SINGLE takes one real record", n == 1 and aimed == 0 and grab_frame(sc)["gen"] == g, "%d shown, %d aimed" % (n, aimed))

    sc.trigger_mode("auto")
    for f, code in ((2.0, 0x04), (2.0, 0x0D), (2.0, 0x10), (3.0, 0x0D)):
        freq(f); sc.timebase(code); sc.trigger_level(on_level); fresh_frame(sc, 3, 12); time.sleep(1.0)
        a = counts(); time.sleep(6.0); s, aimed, _ = since(a)
        rec("%g Hz at %02X keeps its trigger" % (f, code), s >= 6 and aimed <= 1, "%d records, %d without a trigger, in 6 s" % (s, aimed))
    for f in (1000.0, 20.0, 5.0):
        freq(f); sc.timebase(0x0D); sc.trigger_level(OFF); fresh_frame(sc, 4, 12)
        sc.trigger_level(on_level); t = time.time(); a = counts(); s = aimed = 0
        while time.time() - t < 10 and s - aimed < 2:
            s, aimed, _ = since(a)
        back = time.time() - t
        time.sleep(0.5); a = counts(); time.sleep(3.0); s2, aimed2, _ = since(a)
        rec("%g Hz: the trigger comes back" % f, s - aimed >= 2 and back < 3 and s2 >= 3 and aimed2 <= 1,
            "after %.1f s, then %d records, %d without a trigger" % (back, s2, aimed2))

    # One channel alone, then neither. Which is which depends on the cables.
    for on, name in (((True, False), "one channel"), ((False, True), "the other channel")):
        j.output(*on); time.sleep(0.5)
        for code in (0x04, 0x0D):
            b, n = off_level(code); rec("%02X, a signal on %s only" % (code, name), b == 0 and n == 6, "%d of %d broken" % (b, n))
    j.output(False, False); time.sleep(0.5)
    for code in (0x04, 0x10):
        sc.timebase(code); sc.trigger_level(OFF); time.sleep(1.5); x, aimed = shown(3.0)
        rec("%02X, flat inputs stay quick" % code, x >= 20 and aimed == 0, "%.1f records a second, %d aimed" % (x, aimed))
    j.output(True, True)

    # Changes straight after a timebase change, refused at 14 before 2026-12-20.
    freq(33.51)
    for k in range(3):
        sc.timebase(0x10); sc.trigger_level(OFF); fresh_frame(sc, 3, 12)
        sc.timebase(0x14); t = time.time(); reply = sc.trigger_level(on_level); took = time.time() - t; a = counts(); s = 0
        while time.time() - t < 15 and s < 2:
            time.sleep(0.3); s = since(a)[0]
        rec("14: a level set straight after the timebase", s >= 2 and "NOT" not in reply and took < 0.5,
            "answered in %.2f s, %d strobes in %.1f s" % (took, s, time.time() - t))
        sc.timebase(0x14); t = time.time(); reply = sc.timebase(0x0D)
        rec("14: and the timebase again", "NOT" not in reply and time.time() - t < 0.5, "%.2f s" % (time.time() - t))


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--selftest", action="store_true")
    ap.add_argument("--out", help="save every record here (.npz)")
    ap.add_argument("--codes", help="only these timebase codes, hex, comma-separated",
                    type=lambda t: [int(c, 16) for c in t.split(",")], default=CODES)
    args = ap.parse_args()
    sys.exit(selftest() if args.selftest else main(args.out, args.codes))
