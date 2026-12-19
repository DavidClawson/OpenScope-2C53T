import json
from lib import *
sc, j = Scope(), JDS6600("/dev/ttyUSB0"); assert own_design(sc)[0]
def freq(f):
    for c in (1, 2): j.freq(f, c)
def breaks(v, f, fs, W=64):
    """Jumps of phase (> 25 deg) between neighbouring windows of 64 samples, and readings beyond the sine."""
    v = np.asarray(v, float); w = 2*np.pi*f/fs*np.arange(1024); p = []
    for i in range(0, 1024, W):
        a = np.column_stack([np.sin(w[i:i+W]), np.cos(w[i:i+W]), np.ones(W)]); c = np.linalg.lstsq(a, v[i:i+W], rcond=None)[0]; p.append(np.arctan2(c[1], c[0]))
    d = np.angle(np.exp(1j*np.diff(p))); return int((abs(d) > np.radians(25)).sum())
out = []
try:
    sc.cmd("mode scope"); sc.cmd("fpga scope acquire normal"); sc.trigger_mode("auto"); sc.cmd("fpga scope edge rising")
    for c in (1, 2): j.waveform("sine", c); j.offset(0, c); j.amp(1.4, c); sc.vdiv(c, 5)
    j.output(True, True)
    for code in (4, 5, 6, 7, 8, 9, 0xA, 0xB, 0xD, 0x10):
        f = round(FS[code]/37.3, 1 if FS[code] < 1e6 else 0); freq(f); sc.timebase(code); row = []
        for name, lev in (("on the signal", 8), ("off the signal", 90), ("on again", 8)):
            sc.trigger_level(lev); q = []
            for k in range(6):
                fr = fresh_frame(sc, commits=3 if k == 0 else 1, timeout=8 + 4096/FS[code]); v = fr["ch1"]
                q.append((amp_at(v, f, FS[code])[1], breaks(v, f, FS[code]), int(min(v)), int(max(v)), fr.get("anchor")))
            row.append("%s: res %.1f breaks %.1f [%d..%d]" % (name, np.mean([x[0] for x in q]), np.mean([x[1] for x in q]), min(x[2] for x in q), max(x[3] for x in q)))
            out.append(dict(code=code, level=name, q=q))
        print("%02X %9.6g MS/s  " % (code, FS[code]/1e6) + " | ".join(row), flush=True)
    sc.trigger_level(8)                                  # the two lost points again, triggered
    for vpp in (.5, 1.4):
        for c in (1, 2): j.amp(vpp, c)
        for f, code in ((1.03, 4), (.103, 7), (55.3, 4), (59.3, 4), (1.03, 4)):
            freq(f*1e6); sc.timebase(code); a = {"ch1": [], "ch2": []}
            for k in range(6):
                fr = fresh_frame(sc, commits=3 if k == 0 else 1, timeout=8)
                for c in a: a[c].append(amp_at(fr[c], f*1e6, FS[code])[:2])
            print("r5 %.1f Vpp %7.3f MHz " % (vpp, f) + "  ".join("%s %.2f res %.2f" % (c, np.mean([x[0] for x in a[c]]), np.max([x[1] for x in a[c]])) for c in a), flush=True)
finally:
    json.dump(out, open("offlevel.json", "w"))
    for c in (1, 2): j.amp(1.0, c); j.freq(1000, c); sc.vdiv(c, 5)
    j.output(False, False); sc.trigger_level(0); sc.timebase(0x10)
