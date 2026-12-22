import json, random
from lib import *
F = [.103, 3.1, 5.3, 10.3, 15.3, 20.7, 25.3, 30.7, 35.3, 40.7, 45.3, 48.3, 51.3, 55.3, 59.3]
random.seed(4)
sc, j = Scope(), JDS6600("/dev/ttyUSB0"); assert own_design(sc)[0]
out = []
def point(g, vpp, f, r, code, n=4):
    a = {c: [] for c in ("ch1", "ch2")}
    for k in range(n):
        fr = fresh_frame(sc, commits=3 if k == 0 else 1, timeout=8)
        for c in a: a[c].append(amp_at(fr[c], f*1e6, FS[code]) + (int(min(fr[c])), int(max(fr[c]))))
    row = dict(g=g, vpp=vpp, f=f, r=r, code=code, **{c: [float(np.mean([x[i] for x in a[c]])) for i in range(5)] + [float(np.std([x[0] for x in a[c]], ddof=1))] for c in a})
    out.append(row); print("%-8s %.3f Vpp %7.3f MHz r%d code %02X  " % (g, vpp, f, r, code) + "  ".join("%s %.2f (sd %.2f) res %.2f [%d..%d]" % (c, row[c][0], row[c][5], row[c][1], row[c][3], row[c][4]) for c in a), flush=True)
def freq(f):
    for c in (1, 2): j.freq(f*1e6, c)
try:
    sc.cmd("mode scope"); sc.cmd("fpga scope acquire normal"); sc.trigger_mode("auto"); sc.trigger_level(0)
    for c in (1, 2): j.waveform("sine", c); j.offset(0, c)
    j.output(True, True)
    for g, vpp, ranges in (("A", 1.4, (5, 6)), ("ctl", .5, (5, 4)), ("B", 5.0, (7, 8)), ("D", .1, (2, 3)), ("E", .025, (0, 1))):
        for c in (1, 2): j.amp(vpp, c)
        fs = F[:]; random.shuffle(fs); half = len(fs)//2
        for f in [1.03] + fs[:half] + [1.03] + fs[half:] + [1.03]:
            freq(f)
            for code in ((7,) if f < 1 else (4, 7) if g == "A" and f in (1.03, 3.1, 10.3, 30.7, 51.3) else (4,)):
                sc.timebase(code)
                for r in ranges:
                    for c in (1, 2): sc.vdiv(c, r)
                    point(g, vpp, f, r, code)
    # the edge of a square wave, rebuilt from many records
    for c in (1, 2): j.waveform("square", c); j.amp(2.0, c); sc.vdiv(c, 6)
    freq(1.0303); sc.timebase(4); recs = []
    for k in range(60):
        fr = fresh_frame(sc, commits=4 if k == 0 else 1, timeout=8); recs.append([fr["ch1"], fr["ch2"]])
    np.save("edge.npy", np.array(recs))
finally:
    json.dump(out, open("sweep.json", "w"))
    for c in (1, 2): j.waveform("sine", c); j.amp(1.0, c); j.freq(1000, c); sc.vdiv(c, 5)
    j.output(False, False); sc.timebase(0x10)
print("done")
