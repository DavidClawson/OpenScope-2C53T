#!/usr/bin/env python3
"""The signal generator (GEN jack, DAC2/PA5), measured with the scope's own CH2.

Checks each frequency the keys offer, the waveforms, the amplitudes, that OFF
holds 0 V, and that CH1's offset (DAC1, the same control register) doesn't move
when the generator runs.

Setup: GEN -> scope CH2, JDS6600 CH1 -> scope CH1 (it makes the trigger). Run it
with the generator at 1 kHz, sine, off, as it is after a boot and after a run.
  python3 scripts/gen_bench.py             run on the bench
  python3 scripts/gen_bench.py --selftest  the measuring code, no hardware
"""
import os
import re
import sys
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bench import JDS6600, BenchError, Scope  # noqa: E402
from exp22_stability import fresh_frame, load_rates  # noqa: E402

N = 1024
# CH1's cycles per record. Not a whole number: the firmware joins a record's two
# halves by finding the step on CH1, and a whole number of cycles leaves none.
REF = 12.37
MV = 39.67                              # CH2 mV per count on range 6 (scope_cal.c)
DAC_CTRL, DAC2_CODE = 0x40007400, 0x40007414
OFF_BITS, ON_BITS = 0x0001, 0x1015      # DAC2's half of the control register
# RMS / peak-to-peak of each shape, in the order SELECT steps through them.
SHAPES = (("sine", 0.3536), ("square", 0.5), ("triangle", 0.2887), ("sawtooth", 0.2887))


def measure(v, fs, around):
    """(Hz, peak-to-peak counts, RMS / peak-to-peak) of a periodic record. The
    frequency is searched for within a factor of 2.5 of `around`."""
    v = np.asarray(v, float)
    x, t = v - v.mean(), np.arange(len(v)) / fs

    def left(f):
        a = np.column_stack([np.sin(2 * np.pi * f * t), np.cos(2 * np.pi * f * t), np.ones(len(t))])
        return ((x - a @ np.linalg.lstsq(a, x, rcond=None)[0]) ** 2).sum()

    grid = np.arange(around / 2.5, around * 2.5, fs / len(v) / 8)
    f, step = grid[int(np.argmin([left(g) for g in grid]))], fs / len(v) / 8
    while step > f * 1e-6:
        f = min((f - step, f, f + step), key=left)
        step /= 1.6
    calm = np.median([v[:-2], v[1:-1], v[2:]], axis=0)   # or noise widens a flat top
    pp = np.percentile(calm, 99.5) - np.percentile(calm, 0.5)
    return f, pp, x.std() / pp if pp else 0.0


def allowed(f, fs):
    """Frequency error to accept: a record of a cycle or two can't say much. A
    clock that is wrong by a factor of two still fails."""
    return 0.005 if f * N / fs > 4 else 0.02


def code_for(f, rates):
    """The timebase with about 12 cycles of f in a record."""
    return min(rates, key=lambda c: abs(np.log(rates[c] / (f * N / 12))))


def middle(v, cycles):
    """The level a sine runs around, whatever part of a cycle is left over."""
    w = 2 * np.pi * cycles / N * np.arange(N)
    return np.linalg.lstsq(np.column_stack([np.sin(w), np.cos(w), np.ones(N)]), v, rcond=None)[0][2]


def selftest():
    rng, bad, rates = np.random.default_rng(5), 0, load_rates()
    for f in (1, 10, 100, 1000, 10000, 25000):
        fs = rates[code_for(f, rates)]
        for true in (f, 2 * f):                          # right, and the old 2x fault
            p = 2 * np.pi * true * np.arange(N) / fs + rng.uniform(0, 6)
            for (name, want), y in zip(SHAPES, (np.sin(p), np.sign(np.sin(p)),
                                                2 / np.pi * np.arcsin(np.sin(p)),
                                                (p / np.pi) % 2 - 1)):
                got, pp, r = measure(np.round(110 + 42 * y + rng.normal(0, 0.7, N)), fs, f)
                ok = abs(got / true - 1) < allowed(f, fs) and abs(pp - 84) < 5 and abs(r - want) < 0.02
                if not ok:
                    print("  FAIL %s at %g Hz: %.3f Hz, %.1f counts, %.3f" % (name, true, got, pp, r))
                bad += not ok
    print("selftest: %d wrong of 48" % bad)
    return 1 if bad else 0


def main():
    if "--selftest" in sys.argv:
        return selftest()
    sc, j, res, skipped, rates = Scope(), JDS6600("/dev/ttyUSB0"), [], [], load_rates()

    def rec(name, ok, detail=""):
        res.append(bool(ok))
        print("  %s %-34s %s" % ("PASS" if ok else "FAIL", name, detail), flush=True)

    def word(addr):
        return int(re.search(r":\s+([0-9A-Fa-f]{8})", sc.cmd("mem read 0x%08X 1" % addr)).group(1), 16)

    def mode():
        return int(re.search(r"current=(\d+)", sc.cmd("mode")).group(1))

    def keys(*names):
        """Press keys on the generator screen, then go back to the scope."""
        t = time.time()
        while mode() != 2:
            was = mode()
            sc.cmd("btn menu")
            while mode() == was:
                if time.time() - t > 20:
                    raise BenchError("MENU doesn't reach the generator screen")
        for n in names:
            sc.cmd("btn " + n)
            time.sleep(0.15)                             # one key per input-task pass
        sc.cmd("mode scope")

    def look(f):
        """CH1 and CH2 of a fresh record with about 12 cycles of f."""
        c = code_for(f, rates)
        j.freq(round(rates[c] * REF / N, 2), 1)
        sc.timebase(c)
        for k in range(8):
            fr = fresh_frame(sc, commits=1 if k else 2, timeout=10 + 8 * N / rates[c])
            a, b = np.asarray(fr["ch1"], float), np.asarray(fr["ch2"], float)
            if fr["ord"] != 1:
                skipped.append("not in time order")      # so it has a break in it
            elif abs(measure(a, N, REF)[0] / REF - 1) > 0.005:
                skipped.append("CH1 reads wrong")        # e.g. taken at the rate before this one
            else:
                return rates[c], a, b
        raise BenchError("8 unusable records in a row: %s" % skipped[-8:])

    try:
        print(sc.cmd("version").strip())
        sc.cmd("mode scope"); sc.trigger_mode("auto")
        j.waveform("sine", 1); j.offset(0, 1); j.amp(2.0, 1); j.output(True, False)
        sc.vdiv(1, 6); sc.vdiv(2, 6)

        print("Off")
        ctrl = word(DAC_CTRL)
        rec("DAC2 holds code 0", ctrl >> 16 == OFF_BITS and word(DAC2_CODE) == 0, "control %08X" % ctrl)
        ch1_half = ctrl & 0xFFFF
        _, a, b = look(1000)
        sc.trigger_level(int(round(((a.min() + a.max()) / 2 - 100) * 168 / 256)))
        _, a, b = look(1000)
        zero, ch1_mid = b.mean(), middle(a, REF)
        rec("CH2 is flat", b.std() < 1.5, "%.2f counts RMS around %.1f" % (b.std(), zero))

        print("On, 1 kHz sine")
        keys(*["up"] * 8, "ok")                          # UP stops at 3.3 V
        ctrl = word(DAC_CTRL)
        rec("DAC2 plays from TMR7 by DMA", ctrl >> 16 == ON_BITS, "control %08X" % ctrl)
        _, a, b = look(1000)
        rec("CH1's DAC half is unchanged", ctrl & 0xFFFF == ch1_half, "%04X" % (ctrl & 0xFFFF))
        rec("CH1's trace hasn't moved", abs(middle(a, REF) - ch1_mid) < 1.5, "%.1f then %.1f" % (ch1_mid, middle(a, REF)))
        print("       GEN runs from %.2f to %.2f V above its OFF level"
              % ((b.min() - zero) * MV / 1e3, (b.max() - zero) * MV / 1e3))

        print("Frequency")                               # PRM: 1k, 10k, 25k, 1, 10, 100
        for k, f in enumerate((1000, 10000, 25000, 1, 10, 100)):
            if k:
                keys("prm")
            fs, _, b = look(f)
            got, pp, _ = measure(b, fs, f)
            rec("%g Hz" % f, abs(got / f - 1) < allowed(f, fs), "%.4f Hz, %.2f Vpp, %.1f cycles seen" % (got, pp * MV / 1e3, f * N / fs))
        keys("prm")                                      # back to 1 kHz

        print("Waveform, changed while it plays")
        for k, (name, want) in enumerate(SHAPES):
            if k:
                keys("select")
            fs, _, b = look(1000)
            got, _, r = measure(b, fs, 1000)
            rec(name, abs(r - want) < 0.025 and abs(got / 1000 - 1) < 0.005, "RMS/pp %.3f, expected %.3f, %.2f Hz" % (r, want, got))
        keys(*["select"] * 5)                            # back to sine

        print("Amplitude")
        for k, volts in enumerate((3.3, 2.0, 1.0, 0.5)):
            if k:
                keys("down")
            fs, _, b = look(1000)
            _, pp, _ = measure(b, fs, 1000)
            rec("%.1f Vpp" % volts, abs(pp * MV / 1e3 - volts) < 0.05 * volts + 0.08, "%.2f Vpp" % (pp * MV / 1e3))

        print("Off again")
        keys("ok")
        _, a, b = look(1000)
        rec("back at the OFF level", b.std() < 1.5 and abs(b.mean() - zero) < 1.5, "%.1f, was %.1f" % (b.mean(), zero))
        rec("CH1's trace hasn't moved", abs(middle(a, REF) - ch1_mid) < 1.5, "%.1f, was %.1f" % (middle(a, REF), ch1_mid))
    finally:
        try:
            j.output(False, False)
        finally:
            j.close()
            sc.close()
    print("%d of %d passed; records skipped: %s" % (sum(res), len(res), ", ".join(skipped) or "none"))
    return 0 if res and all(res) else 1


if __name__ == "__main__":
    sys.exit(main())
