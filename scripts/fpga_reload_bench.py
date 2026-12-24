#!/usr/bin/env python3
"""Can the FPGA be reloaded while the scope is running, and how long does it take?
(EXP-107, docs/design/fpga_design_library.md steps 1 and 2)

`fpga configbb` loads the built-in design again. Loading a design over itself
looks the same whether it worked or not, so before every load we set register 0F
to 0. It powers up as 3 and the firmware never writes it: 3 afterwards means the
FPGA really started over. Some loads are left out on purpose; if one of those
reads 3 as well, the run is VOID.

After every load it also checks that captures resume, and with --hz that a known
signal on CH1 still reads right.

Setup: guest-ownfpga-coldtrace (or any image with our FPGA design). Leave the
buttons alone.
  python3 scripts/fpga_reload_bench.py --restart             first: is 0F a fair test?
  python3 scripts/fpga_reload_bench.py                       one load
  python3 scripts/fpga_reload_bench.py --loads 100 --hz 1000 --json reload.json
  python3 scripts/fpga_reload_bench.py --selftest            no hardware
"""
import argparse
import json
import os
import re
import statistics
import sys
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

READ = [0x0E] + [0xFF] * 29                   # reply bytes 24..29 hold the registers
TIMEBASE = "10"                               # 12.5 kS/s: 0F only matters at the fast rates
WAITS_MS = 710                                # fixed waits in the loader: 100 + 600 + 5 x 2
POWER_OFF = ("Power the FPGA off: hold POWER to Goodbye, unplug USB, wait 10 s with the "
             "screen dark, plug in, hold POWER.")


class Void(Exception):
    pass


def reply(text):
    """Registers from a `spi3 seq .. 0E FF..` answer, or None if it isn't our design's."""
    m = re.search(r"MISO:([0-9A-Fa-f| ]+)", text)
    b = [int(x, 16) for x in m.group(1).split("|")[-1].split()] if m else []
    if len(b) != len(READ) or b[1:4] != [0xC3, 0x0E, 0xA5]:
        return None
    return {"0B": b[24] << 8 | b[25], "0A": b[26] & 7, "08": b[27], "0F": b[29] & 3}


def read(sc):
    """Two tries, so one bad reading isn't taken for a lost design."""
    return reply(sc.seq(*READ)) or reply(sc.seq(*READ))


def ok_count(sc):
    m = re.search(r"SPI3 OK: (\d+)", sc.cmd("status"))
    if not m:
        raise Void("no `SPI3 OK` in `status`")
    return int(m.group(1))


def captures(sc, sleep, hz):
    """'' if new records arrive (and read `hz`), else what is wrong."""
    a = ok_count(sc)
    sleep(0.5)                                # about 5 records at 12.5 kS/s
    n = ok_count(sc) - a
    if n < 2:
        return "captures stopped (%d in 0.5 s)" % n
    if hz:
        got = [float(x) for x in re.findall(r"ANSWER\s+([\d.]+) Hz", sc.cmd("fpga scope freq 5", 6.0))]
        if len(got) < 3:
            return "only %d of 5 frequency readings" % len(got)
        if abs(statistics.median(got) / hz - 1) > 0.02:
            return "reads %.1f Hz, not %g" % (statistics.median(got), hz)
    return ""


def resend(sc):
    """The firmware doesn't know the FPGA forgot its settings; a timebase write
    makes it send the edge, format and trigger position again."""
    sc.cmd("fpga scope timebase " + TIMEBASE)


def load(sc, clock):
    t = clock()
    text = sc.cmd("fpga configbb", 15.0)
    ms = (clock() - t) * 1000
    if "not compiled" in text or "DONE_FINAL" not in text:
        raise Void("this image can't reload: %r" % text.strip()[:120])
    return ms, "CONFIG TOOK" in text


def plan(loads, rng):
    """True = load, False = left out. The first is always left out."""
    out = max(1, loads // 10)
    rest = [True] * loads + [False] * (out - 1)
    return [False] + [rest[i] for i in rng.permutation(len(rest))]


def run(sc, loads, hz=None, path=None, seed=1, sleep=time.sleep, clock=time.monotonic):
    rng, rows, lost = np.random.default_rng(seed), [], False
    resend(sc)
    sleep(0.5)
    first = read(sc)
    if first is None:
        raise Void("the FPGA isn't running our design. " + POWER_OFF)
    level = re.search(r"exactly (\d+)/16", sc.cmd("fpga scope level"))
    bad = captures(sc, sleep, hz)
    if bad:
        raise Void("before any load: %s. Check the signal and the trigger level" % bad)
    idle = []                                 # what a shell command costs by itself
    for _ in range(5):
        t = clock()
        sc.seq(*READ)
        idle.append((clock() - t) * 1000)
    idle = statistics.median(idle)

    try:
        for i, do in enumerate(plan(loads, rng)):
            sc.seq(0x0F, 0x00)
            before = read(sc)
            if before is None or before["0F"] != 0:
                raise Void("couldn't set 0F to 0 (read %s)" % (before,))
            r = {"load": do, "ms": None, "done": None, "problem": ""}
            if do:
                r["ms"], r["done"] = load(sc, clock)
                r["ms"] -= idle
            else:
                sleep(1.5)
            after = read(sc)
            r["after"] = after
            if after is None:
                r["problem"] = "the FPGA lost its design"
                load(sc, clock)
                lost = read(sc) is None
                r["problem"] += "; a second load " + ("didn't bring it back" if lost else "brought it back")
            else:
                r["reloaded"] = after["0F"] == 3
                if do and not r["reloaded"]:
                    r["problem"] = "0F still 0: not loaded, or registers survive a load"
            if not lost:
                resend(sc)
                sleep(0.25)
                r["problem"] = r["problem"] or captures(sc, sleep, hz)
                back = read(sc)
                if not r["problem"] and (back is None or (back["0A"], back["0B"]) != (first["0A"], first["0B"])):
                    r["problem"] = "settings didn't come back: %s, were %s" % (back, first)
            rows.append(r)
            print("  %3d %-8s %s" % (i + 1, "load" if do else "left out",
                  r["problem"] or ("%.0f ms" % r["ms"] if do else "0F still 0" if not r.get("reloaded") else "0F CHANGED")))
            if lost:
                print("  STOPPED. " + POWER_OFF)
                break
    finally:
        if not lost:
            sc.seq(0x0F, 0x03)
            if level:
                sc.cmd("fpga scope level x16 " + level.group(1))
            resend(sc)
        if path:
            with open(path, "w") as f:
                json.dump({"first": first, "idle_ms": idle, "hz": hz, "rows": rows}, f, indent=1)

    return report(rows, loads)


def restart(sc, reopen):
    """Is 0F a fair test? A load after a processor restart is known to work, so 0F
    must come back as 3. If it stays 0, registers survive a load and 0F proves nothing."""
    if read(sc) is None:
        raise Void("the FPGA isn't running our design. " + POWER_OFF)
    sc.seq(0x0F, 0x00)
    before = read(sc)
    if before is None or before["0F"] != 0:
        raise Void("couldn't set 0F to 0 (read %s)" % (before,))
    after = read(reopen())
    if after is None:
        raise Void("no answer from our design after the restart")
    if after["0F"] == 3:
        print("PASS: the restart's load put 0F back to 3, so 0F is a fair test")
        return 0
    print("FAIL: 0F is %d after a load that works. Don't use it to judge a reload" % after["0F"])
    return 1


def report(rows, loads):
    did, out = [r for r in rows if r["load"]], [r for r in rows if not r["load"]]
    good = [r for r in did if not r["problem"]]
    noticed = [r for r in out if r["after"] and not r["reloaded"]]
    print("\n%d of %d loads worked; %d left out on purpose, %d noticed" % (len(good), loads, len(out), len(noticed)))
    if not out or len(noticed) != len(out):
        print("VOID: 0F changed without a load, so it proves nothing")
        return 2
    broken = [r for r in out if r["problem"]]
    if broken:
        print("VOID: trouble without a load too: " + broken[0]["problem"])
        return 2
    if good:
        ms = [r["ms"] for r in good]
        print("a load takes %.0f ms (%.0f to %.0f); about %d of that is fixed waiting"
              % (statistics.median(ms), min(ms), max(ms), WAITS_MS))
        n = sum(r["after"]["0A"] != rows[0]["after"]["0A"] for r in good)
        print("the FPGA had lost its record format after %d of them, until the timebase was sent again" % n)
        n = sum(not r["done"] for r in good)
        if n:
            print("note: `configbb` reported failure for %d loads that worked" % n)
    return int(len(good) != loads)


def selftest():
    import contextlib
    import io
    from bench import Scope, ScriptedTransport

    class Fake:
        """A scope whose load can fail in the ways we need to tell apart."""

        def __init__(self, dud=(), dead=(), dead2=False, stall=(), leak=False, wrong=False, hz=1000.0):
            self.__dict__.update(dud=dud, dead=dead, dead2=dead2, stall=stall, leak=leak, wrong=wrong, hz=hz)
            self.t, self.n, self.ok, self.stalled, self.alive = 0.0, 0, 0, False, not wrong
            self.reg = {0x0F: 3, 0x0A: 2, 0x08: 0x90}

        def sleep(self, s):
            self.t += s
            self.ok += 0 if self.stalled else int(s * 10)
            if self.leak and s > 1.2:
                self.reg[0x0F] = 3

        def clock(self):
            return self.t

        def answer(self, line):
            assert len(line) < 128, "longer than the shell's line"
            self.t += 0.004
            if line == "fpga configbb":
                self.n += 1
                self.t += 0.95
                if self.n in self.dud:
                    return "DONE_FINAL(bit13)=YES -- CONFIG TOOK\r\n>"      # it lies
                self.alive = self.n not in self.dead and not (self.dead2 and self.n - 1 in self.dead)
                self.stalled = self.n in self.stall
                self.reg = {0x0F: 3, 0x0A: 0, 0x08: 0xAD}
                return "DONE_FINAL(bit13)=YES -- CONFIG TOOK\r\n>"
            if line.startswith("fpga scope timebase"):
                self.reg[0x0A] = 2
                return "ok\r\n>"
            if line.startswith("fpga scope level"):
                if "x16" in line:
                    self.reg[0x08] = int(line.split()[-1]) >> 4
                return "exactly %d/16\r\n>" % (0x90 * 16)
            if line == "status":
                return "SPI3 OK: %d\r\n>" % self.ok
            if line.startswith("fpga scope freq"):
                return "".join("  0  ANSWER    %.3f Hz\r\n" % self.hz for _ in range(5)) + ">"
            b = [int(x, 16) for x in line[len("spi3 seq "):].split()]
            r = [0] * len(b)
            if b[0] == 0x0E and self.alive:
                r[:4] = [0, 0xC3, 0x0E, 0xA5]
                r[24], r[25], r[26], r[27], r[29] = 2, 0, 0x80 | self.reg[0x0A], self.reg[0x08], 0x80 | self.reg[0x0F]
            elif self.alive and b[0] == 0x0F:
                self.reg[0x0F] = b[1]
            return "MISO:" + "".join(" %02X" % x for x in r) + "\r\n>"

    bad = []

    def case(name, want, text, loads=30, hz=None, **kw):
        f, out = Fake(**kw), io.StringIO()
        with contextlib.redirect_stdout(out):
            try:
                rc = run(Scope(transport=ScriptedTransport(f.answer)), loads, hz, sleep=f.sleep, clock=f.clock)
            except Void as e:
                rc = 2
                print("VOID: %s" % e)
        if rc != want or text not in out.getvalue():
            bad.append("%s: rc %d, wanted %d and %r\n%s" % (name, rc, want, text, out.getvalue()[-500:]))
        if f.alive and not kw.get("wrong") and f.reg != {0x0F: 3, 0x0A: 2, 0x08: 0x90}:
            bad.append("%s: registers not put back: %s" % (name, f.reg))

    case("all good", 0, "30 of 30 loads worked; 3 left out on purpose, 3 noticed", hz=1000.0)
    case("one load", 0, "1 of 1 loads worked; 1 left out on purpose, 1 noticed", loads=1)
    case("time", 0, "a load takes 950 ms")
    case("a load that did nothing but says it did", 1, "0F still 0: not loaded", dud=(7,))
    case("design lost, second load helps", 1, "brought it back", dead=(5,))
    case("design lost for good", 1, "STOPPED", dead=(5,), dead2=True)
    case("captures stop", 1, "captures stopped", stall=(9,))
    case("0F changes by itself", 2, "proves nothing", leak=True)
    case("stock's design", 2, "isn't running our design", wrong=True)
    for name, want, back in (("restart resets 0F", 0, 3), ("0F survives a restart", 1, 0), ("no design after a restart", 2, None)):
        f = Fake()
        sc = Scope(transport=ScriptedTransport(f.answer))

        def reopen():
            assert f.reg[0x0F] == 0, "0F wasn't set to 0 before the restart"
            f.alive, f.reg[0x0F] = back is not None, back
            return sc
        with contextlib.redirect_stdout(io.StringIO()):
            try:
                rc = restart(sc, reopen)
            except Void:
                rc = 2
        if rc != want:
            bad.append("%s: rc %d, wanted %d" % (name, rc, want))
    f = Fake(hz=900.0)
    try:
        run(Scope(transport=ScriptedTransport(f.answer)), 1, 1000.0, sleep=f.sleep, clock=f.clock)
        bad.append("a wrong frequency before any load must void the run")
    except Void:
        pass
    print("selftest:", "FAILED " + "; ".join(bad) if bad else "passed")
    return int(bool(bad))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--loads", type=int, default=1)
    ap.add_argument("--hz", type=float, help="frequency on CH1, 100 to 3000")
    ap.add_argument("--json", help="write every load to this file")
    ap.add_argument("--scope", default="/dev/ttyACM0")
    ap.add_argument("--restart", action="store_true", help="check 0F across a pinhole reset")
    ap.add_argument("--selftest", action="store_true")
    a = ap.parse_args()
    if a.selftest:
        return selftest()
    if a.loads < 1:
        ap.error("--loads must be at least 1")
    from bench import Scope
    sc = Scope(a.scope)
    print(sc.cmd("version").strip())

    def reopen():
        sc.close()
        input("Press the pinhole reset. LEAVE USB PLUGGED IN: a power cycle would also give 3.\n"
              "When the scope screen is back, press Enter. ")
        return Scope(a.scope)

    try:
        if a.restart:
            return restart(sc, reopen)
        return run(sc, a.loads, a.hz, a.json)
    except Void as e:
        print("VOID: %s" % e)
        return 2


if __name__ == "__main__":
    sys.exit(main())
