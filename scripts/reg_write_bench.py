#!/usr/bin/env python3
"""Does the FPGA miss register writes? (#173, EXP-106)

We send each scope register once and never check it. Our own FPGA design reports
some registers back in its 0E reply, so every write here is read back, two ways:
  raw       three registers per `spi3 seq` command: level (08), trigger
            position (0B) and record format (0A)
  firmware  the level through `fpga scope level`, the way the buttons send it
Some writes are left out on purpose. If the readback doesn't notice every one of
them, the run is VOID. The sample rate (01) can't be read back.

Setup: only USB, guest-ownfpga-coldtrace. Leave the buttons alone.
  python3 scripts/reg_write_bench.py [--raw 4000] [--firmware 400]
  python3 scripts/reg_write_bench.py --selftest     no hardware
"""
import argparse
import os
import re
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

READ = [0x0E] + [0xFF] * 27                   # reply bytes 24..27 hold the registers
REGS = ("08", "0B", "0A")


class Bad(Exception):
    pass


def reply(text):
    """The registers in a `spi3 seq ... | 0E FF..` answer: {name: value}."""
    m = re.search(r"MISO:([0-9A-Fa-f| ]+)", text)
    b = [int(x, 16) for x in m.group(1).split("|")[-1].split()] if m else []
    if len(b) != len(READ) or b[1:4] != [0xC3, 0x0E, 0xA5]:
        raise Bad("not our design's 0E reply: %r" % text.strip()[:160])
    return {"08": b[27], "0B": b[24] << 8 | b[25], "0A": b[26] & 7}


def frame(name, v):
    return [int(name, 16)] + ([v >> 8, v & 0xFF] if name == "0B" else [v]) + ["|"]


def read(sc):
    return reply(sc.seq(*READ))


def differ(rng, avoid, lo, hi, step=1):
    """A value the register can't already hold: not the last one, and not the
    firmware's own, which it writes again by itself at every capture (0A)."""
    while True:
        v = int(rng.integers(lo, hi)) * step
        if v not in avoid:
            return v


class Tally:
    def __init__(self):
        self.sent = self.lost = self.badread = self.left_out = self.noticed = 0

    def judge(self, sc, want, got, omitted, name):
        """One register after one write (or none, if omitted)."""
        wrong = got[name] != want[name]
        if omitted:
            self.left_out += 1
            self.noticed += wrong
            return
        self.sent += 1
        if wrong:
            again = read(sc)[name]            # a bad reading, or a register that is wrong?
            self.lost += again != want[name]
            self.badread += again == want[name]
            print("    write %d, register %s: want %X, read %X, then %X" % (self.sent, name, want[name], got[name], again))


def raw(sc, n, rng, boot):
    t, now = Tally(), boot
    for _ in range(n):
        want = {"08": differ(rng, (now["08"], boot["08"]), 40, 240), "0B": differ(rng, (now["0B"], boot["0B"]), 50, 450, 2),
                "0A": differ(rng, (now["0A"], boot["0A"]), 0, 8)}
        skip = REGS[rng.integers(3)] if rng.random() < 0.02 else None
        got = reply(sc.seq(*sum((frame(r, want[r]) for r in REGS if r != skip), []), *READ))
        for r in REGS:
            t.judge(sc, want, got, r == skip, r)
        now = got
    return t


def firmware(sc, n, rng, boot):
    t, now = Tally(), read(sc)["08"]
    for _ in range(n):
        skip = rng.random() < 0.05
        q = differ(rng, (now, boot["08"]), 40, 240)
        if not skip:
            m = re.search(r"exactly (\d+)/16", sc.cmd("fpga scope level x16 %d" % (16 * q)))
            if not m or int(m.group(1)) != 16 * q:
                raise Bad("the firmware refused the level")
        got = read(sc)
        t.judge(sc, {"08": q}, got, skip, "08")
        now = got["08"]
    return t


def report(name, t):
    void = t.left_out < 10 or t.noticed != t.left_out
    print("  %-8s %d writes: %d lost, %d bad readings; left out on purpose %d, noticed %d%s" % (
        name, t.sent, t.lost, t.badread, t.left_out, t.noticed, "   VOID" if void else ""))
    if not void and not t.lost:
        print("           so fewer than 1 in %d are lost (95%%)" % (t.sent // 3))
    return 2 if void else int(t.lost > 0)


def run(sc, n_raw, n_fw, seed=1):
    rng, boot = np.random.default_rng(seed), read(sc)
    level = re.search(r"exactly (\d+)/16", sc.cmd("fpga scope level"))
    try:
        rc = [report("raw", raw(sc, n_raw, rng, boot)), report("firmware", firmware(sc, n_fw, rng, boot))]
    finally:
        # The firmware doesn't know about the raw writes, so put its values back.
        for _ in range(5):
            sc.seq(*frame("0B", boot["0B"]), *frame("0A", boot["0A"]), *READ)
            if level:
                sc.cmd("fpga scope level x16 %s" % level.group(1))
            if read(sc) == boot:
                break
        else:
            print("  NOT RESTORED: turn the scope off and on")
    return max(rc)


def selftest():
    import contextlib
    import io
    from bench import Scope, ScriptedTransport

    def fake(lose=0.0, misread=0.0):
        rng, reg, fw = np.random.default_rng(9), {8: 0xAD, 11: 256, 10: 2}, [0xAD0]
        writes = [0, 0]                       # seen, dropped

        def put(op, v):
            writes[0] += 1
            if rng.random() < lose:
                writes[1] += 1
            else:
                reg[op] = v

        def answer(line):
            if line.startswith("fpga scope level"):
                if "x16" in line:
                    fw[0] = int(line.split()[-1]); put(8, fw[0] >> 4)
                return "trigger level 0 -> reg 0x08 code 0x00 in force; exactly %d/16\r\n>" % fw[0]
            out, reg[10] = [], 2                  # the firmware's own rewrite
            for f in line[len("spi3 seq "):].split("|"):
                b = [int(x, 16) for x in f.split()]
                if b[0] == 0x0E:
                    r = [0x80] * len(b); r[:4] = [0, 0xC3, 0x0E, 0xA5]
                    r[24], r[25], r[26], r[27] = reg[11] >> 8, reg[11] & 0xFF, 0x80 | reg[10], reg[8]
                    if rng.random() < misread:
                        r[27] ^= 4
                    out.append(r)
                else:
                    put(b[0], b[1] << 8 | b[2] if b[0] == 11 else b[1])
                    out.append([0] * len(b))
            assert len(line) < 128, "longer than the shell's line"
            return "MISO:" + " |".join("".join(" %02X" % x for x in f) for f in out) + "\r\n>"
        return Scope(transport=ScriptedTransport(answer)), reg, writes

    bad = []

    def case(name, want_rc, exact=False, **kw):
        sc, reg, writes = fake(**kw)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = run(sc, 1500, 300)
        lost = sum(int(x) for x in re.findall(r"(\d+) lost,", out.getvalue()))
        if rc != want_rc or (exact and not 0 <= writes[1] - lost <= 2):
            bad.append("%s: rc %d, counted %d of %d\n%s" % (name, rc, lost, writes[1], out.getvalue()[-400:]))
        if reg != {8: 0xAD, 11: 256, 10: 2}:
            bad.append("%s: registers not put back: %s" % (name, reg))

    case("nothing lost", 0)
    case("1 in 300 lost", 1, exact=True, lose=1 / 300)      # the Hantek's rate; the restore may lose some too
    case("bad readings only", 0, misread=1 / 300)
    t = Tally(); t.sent, t.left_out, t.noticed = 1000, 20, 19
    with contextlib.redirect_stdout(io.StringIO()):
        if report("control", t) != 2:
            bad.append("an omission nobody noticed must void the run")
    print("selftest:", "FAILED " + "; ".join(bad) if bad else "passed")
    return int(bool(bad))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--raw", type=int, default=4000, help="commands, three writes each")
    ap.add_argument("--firmware", type=int, default=400)
    ap.add_argument("--scope", default="/dev/ttyACM0")
    ap.add_argument("--selftest", action="store_true")
    a = ap.parse_args()
    if a.selftest:
        return selftest()
    from bench import Scope
    sc = Scope(a.scope)
    print(sc.cmd("version").strip())
    try:
        return run(sc, a.raw, a.firmware)
    except Bad as e:
        print("VOID: %s" % e)
        return 2


if __name__ == "__main__":
    sys.exit(main())
