#!/usr/bin/env python3
"""Remote settings (GET_STATE, SET_MODE, SET_PARAM, ACTION) checked on a unit.

Each write is read back through the STATE it returns and, where the shell can
see the hardware or the screen state, through the shell as well. The last step
switches views as fast as the link allows while the FFT is being drawn.

  python3 scripts/bench_remote_state.py [--only stress] [--stress 300]

Leaves the settings as it found them. Needs a build that starts in the scope.
"""
import argparse
import os
import re
import struct
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "openscope_host"))
from openscope import device, proto  # noqa: E402

GET, MODE, SET, ACT, RSP = 0x23, 0x24, 0x2A, 0x2B, 0x92
proto.ERRORS.update({0x0E: "HW_REFUSED", 0x0F: "UNKNOWN_KEY", 0x10: "READ_ONLY", 0x11: "OUTCOME_UNKNOWN"})
KEYS = {  # name: (tag, struct format)
    "mode": (0x01, "B"), "theme": (0x02, "B"), "startup": (0x03, "B"), "math": (0x04, "B"), "math.op": (0x05, "B"),
    "persist": (0x06, "B"), "capture.gen": (0x07, "I"), "timebase": (0x10, "B"), "timebase.hw": (0x11, "B"),
    "sample_rate": (0x12, "I"), "sample_rate.tier": (0x13, "B"), "running": (0x14, "B"), "view": (0x15, "B"),
    "graticule": (0x16, "B"), "softtrig": (0x17, "B"), "counts_per_div": (0x18, "H"), "trig.mode": (0x19, "B"),
    "trig.edge": (0x1A, "B"), "trig.source": (0x1B, "B"), "trig.level": (0x1C, "h"), "trig.x": (0x1D, "i"),
    "trig.code": (0x1E, "B"), "active_ch": (0x1F, "B"), "trig.state": (0x51, "B"), "readout": (0x52, "B"),
    "meter.function": (0x30, "B"), "meter.layout": (0x31, "B"), "meter.rel": (0x32, "B"), "meter.hold": (0x33, "B")}
for _c in (1, 2):
    for _o, (_n, _f) in enumerate((("enabled", "B"), ("vdiv", "B"), ("coupling", "B"), ("probe", "B"),
                                   ("uv_per_div", "I"), ("vdiv.tier", "B"))):
        KEYS["ch%d.%s" % (_c, _n)] = (0x18 + 8 * _c + _o, _f)
BY_TAG = {t: (n, f) for n, (t, f) in KEYS.items()}


def decode(payload):
    if payload[0] != 1:
        raise ValueError("state version %d" % payload[0])
    out, i = {}, 1
    while i < len(payload):
        tag, n = payload[i], payload[i + 1]
        v = payload[i + 2:i + 2 + n]
        if len(v) != n:
            raise ValueError("entry 0x%02X is cut short" % tag)
        i += 2 + n
        if tag in BY_TAG:
            name, f = BY_TAG[tag]
            if struct.calcsize("<" + f) != n:
                f = {1: "B", 2: "h", 4: "i"}[n]        # an older firmware's type: follow it
                KEYS[name] = (tag, f)
            out[name] = struct.unpack("<" + f, v)[0]
    return out


class Bench:
    def __init__(self):
        self.d, self.res = device.Device.open(), []

    def rec(self, name, ok, detail=""):
        self.res.append(bool(ok))
        print("  %s %-46s %s" % ("PASS" if ok else "FAIL", name, detail), flush=True)

    def sh(self, cmd):
        t = self.d.shell(cmd)
        return t if isinstance(t, str) else t.decode("latin1")

    def get(self):
        return decode(self.d.request(GET, b"", (RSP,)).payload)

    def raw(self, cmd, payload, expect=(RSP,)):
        """The STATE after it, or the NAK's name."""
        try:
            f = self.d.request(cmd, payload, expect)
            return decode(f.payload) if f.cmd == RSP else "ACK"
        except device.Nak as e:
            return proto.ERRORS.get(e.code, hex(e.code))

    def mode(self, m):
        return self.raw(MODE, bytes([m]))

    def set(self, name, v):
        tag, f = KEYS[name]
        try:
            return self.raw(SET, bytes([tag]) + struct.pack("<" + f, v))
        except struct.error:
            return "does not fit the wire type"

    def uptime(self):
        h, m, s = re.search(r"Uptime: (\d+):(\d+):(\d+)", self.sh("uptime")).groups()
        return int(h) * 3600 + int(m) * 60 + int(s)


def settings(b):
    st = b.get()
    b.rec("STATE has every key", set(KEYS) <= set(st), "missing: %s" % sorted(set(KEYS) - set(st)))
    s = b.mode(0); b.rec("SET_MODE scope", isinstance(s, dict) and s["mode"] == 0, str(s)[:60])
    keep = {k: s[k] for k in ("theme", "graticule", "softtrig", "readout", "trig.edge", "trig.mode", "trig.level", "trig.x",
                              "timebase", "ch1.vdiv", "ch1.probe", "ch1.coupling", "ch2.enabled", "trig.source", "math")}
    try:
        for k, v in (("theme", 1), ("graticule", 1 - s["graticule"]), ("softtrig", 1 - s["softtrig"]), ("readout", 2),
                     ("trig.edge", 1), ("trig.mode", 1), ("math", 1), ("timebase", 0x0F), ("ch1.vdiv", 6), ("ch1.probe", 1),
                     ("ch1.coupling", 1), ("trig.level", -20), ("running", 0), ("running", 1), ("ch2.enabled", 1), ("trig.source", 1)):
            r = b.set(k, v); b.rec("%s = %d" % (k, v), isinstance(r, dict) and r[k] == v, r if isinstance(r, str) else "")
        r = b.get(); b.rec("the FPGA has the timebase", r["timebase.hw"] == 0x0F, "0x%02X" % r["timebase.hw"])
        # The pins, read back: the STATE byte alone cannot see CH2 fed from CH1 (#168).
        routing = lambda: re.search(r"channel routing: (.*)", b.sh("status")).group(1).strip()
        for on, want in ((0, "PC2 H PC1 H"), (1, "PC2 H PC1 L")):
            b.set("ch2.enabled", on); t = routing(); b.rec("input routing, CH2 %s" % ("on" if on else "off"), t.startswith(want), t)
        b.set("trig.source", 1)
        r = b.set("ch2.enabled", 0); b.rec("source follows a channel switched off", isinstance(r, dict) and r["trig.source"] == 0)
        for name, want, cmd, p in (
                ("timebase 21", "BAD_ARG", SET, b"\x10\x15"), ("unknown tag", "UNKNOWN_KEY", SET, b"\x40\x01"),
                ("read-only tag", "READ_ONLY", SET, b"\x12\0\0\0\0"), ("wrong length", "BAD_LENGTH", SET, b"\x10\x01\x02"),
                ("GND coupling", "UNSUPPORTED", SET, b"\x22\x02"), ("meter key in scope", "UNSUPPORTED_IN_MODE", SET, b"\x30\x01"),
                ("mode 4", "BAD_ARG", MODE, b"\x04"), ("unknown action", "UNKNOWN_KEY", ACT, b"\x09\x00")):
            before = b.get(); r = b.raw(cmd, p); after = b.get()
            drift = [k for k in before if before[k] != after[k] and k not in ("capture.gen", "trig.state")]
            b.rec("refused: " + name, r == want and not drift, "%s %s" % (r if isinstance(r, str) else "accepted", drift or ""))
    finally:
        for k, v in keep.items():
            b.set(k, v)
    b.rec("settings put back", all(b.get()[k] == v for k, v in keep.items()))


def position(b):
    """On the screen a timebase change keeps the column; off it, the time (trig_pos.h)."""
    b.mode(0); b.set("timebase", 0x10)
    col = lambda: int(re.search(r"asked (?:sample|column) (-?\d+)", b.sh("fpga scope hpos")).group(1))
    far = "C3 0E" in b.sh("spi3 opread 0E 8")
    for tx in (200, 6, 244) + ((-1120, -57000) if far else ()):   # 6..244 on screen since #200
        r = b.set("trig.x", tx); c = col()
        b.rec("trig.x %d" % tx, isinstance(r, dict) and r["trig.x"] == tx and c == tx, "%s, scope has %d" % (r if isinstance(r, str) else r["trig.x"], c))
    hi = int(re.search(r"\.\.(-?\d+)\]", b.sh("fpga scope hpos 99999")).group(1)) + 1        # one past the scope's own limit
    r = b.set("trig.x", hi); b.rec("trig.x %d refused" % hi, r == "BAD_ARG", r if isinstance(r, str) else str(r["trig.x"]))
    b.set("timebase", 0x0F); b.set("trig.x", 240); r = b.set("timebase", 0x10)
    b.rec("on screen: the column stays", isinstance(r, dict) and r["trig.x"] == 240 == col(), str(r)[:40] if isinstance(r, str) else r["trig.x"])
    if far:
        b.set("timebase", 0x0F); b.set("trig.x", 125 - 1600); r = b.set("timebase", 0x10); c = col()
        b.rec("off screen: the time stays", isinstance(r, dict) and r["trig.x"] == c == 125 - 800, "STATE %s, scope has %d" % (r["trig.x"] if isinstance(r, dict) else r, c))
    b.set("trig.x", 125)


def modes(b):
    bar = lambda: re.search(r"bar (\w+)", b.sh("ui softkeys")).group(1)
    was = re.search(r"softkeys: (\S+),", b.sh("ui softkeys")).group(1).lower()
    b.mode(0); b.sh("ui softkeys auto"); b.mode(1); b.mode(0); time.sleep(0.6); idle = bar()
    b.d.request(proto.CMD_BUTTON, bytes([proto.BUTTONS["MOVE"]]), (proto.RSP_ACK,)); time.sleep(0.6); up = bar()
    b.mode(1); b.mode(0); time.sleep(0.6); after = bar()      # well inside the bar's own hold time
    b.rec("SET_MODE hides the softkey bar", idle == after != up, "idle %s, key %s, after %s" % (idle, up, after))
    print("  (softkeys were: %s)" % was); b.sh("ui softkeys " + ("auto" if was.startswith("auto") else "off" if was.startswith("off") else "always"))
    for m, n in ((1, "meter"), (2, "siggen"), (3, "settings"), (0, "scope")):
        r = b.mode(m); st = proto.parse_status(b.d.request(proto.CMD_STATUS, b"", (proto.RSP_STATUS,)).payload)
        b.rec("SET_MODE " + n, isinstance(r, dict) and r["mode"] == m == st.mode, "STATUS: " + st.mode_name)
        if m == 1:
            for v in (1, 2, 4, 0):
                r = b.set("meter.layout", v); b.rec("meter.layout %d" % v, isinstance(r, dict) and r["meter.layout"] == v, r if isinstance(r, str) else "")
            b.rec("reset min/max", b.raw(ACT, b"\x01\x00", (proto.RSP_ACK,)) == "ACK")
        elif m == 3:
            b.rec("timebase refused outside the scope", b.set("timebase", 0x10) == "UNSUPPORTED_IN_MODE")
    time.sleep(1.0); g = b.get()["capture.gen"]; time.sleep(1.5)
    b.rec("captures run again", b.get()["capture.gen"] != g)


def stress(b, n):
    """FFT, then Time, at varying moments of the drawing. A reset shows as uptime going back."""
    b.mode(0); t0 = b.uptime(); w0 = time.time(); done = 0
    try:
        for i in range(n):
            for v in (1 + i % 3, 0):                # FFT, split, waterfall; then Time
                r = b.set("view", v)
                if not isinstance(r, dict) or r["view"] != v:
                    raise RuntimeError("view %d: %s" % (v, r))
                time.sleep(0.02 + (i * 7 % 60) / 1000.0)
            done += 1
        up, gone = b.uptime(), time.time() - w0
        b.rec("%d view round trips while drawing" % n, up >= t0, "uptime %d -> %d, %.0f s" % (t0, up, gone))
        g = b.get()["capture.gen"]; time.sleep(1.5); b.rec("still capturing", b.get()["capture.gen"] != g)
        b.set("view", 1); time.sleep(1.0); r = b.get(); b.rec("FFT view still works", r["view"] == 1); b.set("view", 0)
    except Exception as e:
        b.rec("%d view round trips while drawing" % n, False, "after %d: %s: %s" % (done, type(e).__name__, e))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", choices=("settings", "position", "modes", "stress"))
    ap.add_argument("--stress", type=int, default=300)
    a = ap.parse_args()
    b = Bench()
    print(b.sh("version").strip())
    b.mode(0); before = b.get()
    try:
        for name, f in (("settings", settings), ("position", position), ("modes", modes), ("stress", lambda x: stress(x, a.stress))):
            if a.only in (None, name):
                print("== " + name); f(b)
    finally:                                    # timebase before trig.x: changing it can move the trigger
        b.mode(0)
        for k in ("view", "timebase", "trig.x"):
            b.set(k, before[k])
    print("%d/%d" % (sum(b.res), len(b.res)))
    return 0 if all(b.res) else 1


if __name__ == "__main__":
    sys.exit(main())
