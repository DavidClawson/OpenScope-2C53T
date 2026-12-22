import json, sys, numpy as np
d = json.load(open("sweep.json"))
dB = lambda x: 20*np.log10(x)
def ref(g, r, c): return [x[c][0] for x in d if x["g"]==g and x["r"]==r and x["f"]==1.03 and x["code"]==4]
combos = [(g, r) for g, rs in (("E",(0,1)),("D",(2,3)),("ctl",(4,5)),("A",(5,6)),("B",(7,8))) for r in rs]
fs = sorted({x["f"] for x in d})
tab = {}
for c in ("ch1", "ch2"):
    print("\n", c, "dB relative to 1.03 MHz"); print("   MHz " + "".join("%8s" % ("r%d%s" % (r, "*" if g=="ctl" and r==5 else "")) for g, r in combos))
    for f in fs:
        row = []
        for g, r in combos:
            m = [x[c][0] for x in d if x["g"]==g and x["r"]==r and x["f"]==f and x["code"]==(7 if f<1 else 4)]
            v = dB(np.mean(m)/np.mean(ref(g, r, c))); row.append(v); tab[c, g, r, f] = v
        print("%7.3f" % f + "".join("%8.2f" % v for v in row))
    print("counts " + "".join("%8.1f" % np.mean(ref(g, r, c)) for g, r in combos))
    print("drift%" + " " + "".join("%8.2f" % (100*np.ptp(ref(g, r, c))/np.mean(ref(g, r, c))) for g, r in combos))
    for g, r in combos:
        hi = [f for f in fs if f > 20]; y = [tab[c, g, r, f] for f in hi]
        k = next((i for i, v in enumerate(y) if v < -3), None)
        print("   r%d %s -3 dB: %s" % (r, g, "not reached by %.1f MHz (%.2f dB)" % (hi[-1], y[-1]) if k is None else "%.1f MHz" % np.interp(3, [-y[k-1], -y[k]], [hi[k-1], hi[k]])))
print("\nSame tone at 12.5 and 125 MS/s (amplitude ratio)")
for x in d:
    if x["g"]=="A" and x["code"]==7 and x["f"]>=1:
        y = [z for z in d if z["g"]=="A" and z["code"]==4 and z["f"]==x["f"] and z["r"]==x["r"]]
        print("  %5.2f MHz r%d  " % (x["f"], x["r"]) + " ".join("%s %.3f" % (c, x[c][0]/np.mean([z[c][0] for z in y])) for c in ("ch1","ch2")))
clip = [x for x in d for c in ("ch1","ch2") if x[c][3] <= 1 or x[c][4] >= 226]; print("clipped points:", len(clip))
e = np.load("edge.npy").astype(float); f0, fs_ = 1.0303e6, 125e6; t = np.arange(1024)/fs_
for i in (0, 1):
    T, V = [], []
    for v in e[:, i]:
        w = 2*np.pi*f0*t; a = np.column_stack([np.sin(w), np.cos(w), np.sin(3*w), np.cos(3*w), np.ones(1024)])
        c = np.linalg.lstsq(a, v, rcond=None)[0]; ph = np.arctan2(c[1], c[0]); T.append(((w + ph)/(2*np.pi) + .25) % 1 / f0 * 1e9); V.append(v)
    T, V = np.concatenate(T), np.concatenate(V); per = 1e9/f0
    lo = np.median(V[(T > .85*per)]); hi = np.median(V[(T > .55*per) & (T < .7*per)])
    b = np.arange(per*.25-60, per*.25+100, 1.0); m = np.array([np.mean(V[(T >= x) & (T < x+1)]) for x in b]); y = (m - lo)/(hi - lo)
    x10 = np.interp(.1, y[:int(np.argmax(y > .6))+1], b[:int(np.argmax(y > .6))+1]); k = int(np.argmax(y > .95)) or len(y)-1
    x90 = np.interp(.9, y[:k+1], b[:k+1]); print("edge ch%d: %d records, 10-90%% %.1f ns, peak %.3f, 0.35/t = %.0f MHz" % (i+1, len(e), x90-x10, y.max(), 350/(x90-x10)))
    s = int(np.argmax(y > .5)); print("   ", " ".join("%.2f" % q for q in y[max(s-12,0):s+30]))
