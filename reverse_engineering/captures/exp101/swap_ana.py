"""Scope channels against generator channels, from the two sweeps (straight and swapped cables).
straight: scope CH1 = S1+G1, CH2 = S2+G2.  swapped: CH1 = S1+G2, CH2 = S2+G1  (dB, each relative to 1.03 MHz)
so  S2-S1 = ((CH2-CH1 straight) + (CH2-CH1 swapped))/2   and   G2-G1 = ((CH2-CH1 straight) - (CH2-CH1 swapped))/2"""
import json, numpy as np
from pathlib import Path
A, B = (json.load(open(n)) for n in ("sweep.json", "swap.json")); dB = lambda x: 20*np.log10(x)
bad = lambda x: max(x["ch1"][1], x["ch2"][1]) >= 1.8
print("points with big leftovers: straight %d, swapped %d of %d; retried %d" % (sum(map(bad, A)), sum(map(bad, B)), len(B), sum(x["attempt"] > 0 for x in B)))
print("clipped swapped:", sum(x[c][3] <= 1 or x[c][4] >= 226 for x in B for c in ("ch1", "ch2")))
def curve(d, g, r, c):
    ok = [x for x in d if x["g"] == g and x["r"] == r and not bad(x)]
    refs = [x[c][0] for x in ok if x["f"] == 1.03 and x["code"] == 4]
    return {f: dB(np.mean([x[c][0] for x in ok if x["f"] == f and x["code"] == (7 if f < 1 else 4)])/np.mean(refs)) for f in sorted({x["f"] for x in ok})}, 100*np.ptp(refs)/np.mean(refs)
def cross(t, lim=-3):
    f = np.array([k for k in sorted(t) if k > 25]); y = np.array([t[k] for k in f]); k = np.flatnonzero(y < lim)
    return ">59.3" if not len(k) else "%.1f" % np.interp(-lim, [-y[k[0]-1], -y[k[0]]], [f[k[0]-1], f[k[0]]])
at50 = lambda t: np.interp(50, sorted(t), [t[k] for k in sorted(t)])
worst = dB(1.10/.95); G = {}
print("range | CH1 at 50: JDS1 JDS2, -3 dB: JDS1 JDS2 | CH2 at 50: JDS2 JDS1, -3 dB: JDS2 JDS1 | S2-S1 50  59.3 | G2-G1 50  59.3 | drift swapped")
for g, r in (("E",0),("E",1),("D",2),("D",3),("ctl",4),("A",5),("A",6),("B",7),("B",8)):
    (s1, _), (s2, _), (w1, d1), (w2, d2) = curve(A,g,r,"ch1"), curve(A,g,r,"ch2"), curve(B,g,r,"ch1"), curve(B,g,r,"ch2")
    fs = [f for f in s1 if f in w1]; S = {f: ((s2[f]-s1[f]) + (w2[f]-w1[f]))/2 for f in fs}; D = {f: ((s2[f]-s1[f]) - (w2[f]-w1[f]))/2 for f in fs}; G[r] = D
    print("r%d | %+.2f %+.2f  %s %s | %+.2f %+.2f  %s %s | %+.2f %+.2f | %+.2f %+.2f | %.1f%% %.1f%%  worst case CH1 %s CH2 %s" % (r, at50(s1), at50(w1), cross(s1), cross(w1), at50(s2), at50(w2), cross(s2), cross(w2), at50(S), S[59.3], at50(D), D[59.3], d1, d2, cross(w1, -3+worst), cross(w2, -3+worst)))
print("G2-G1 by frequency, mean over ranges (spread):", "  ".join("%g: %+.2f (%.2f)" % (f, np.mean([G[r][f] for r in G if f in G[r]]), np.ptp([G[r][f] for r in G if f in G[r]])) for f in sorted(G[6])))
if Path("edge_swap.npy").exists():
    for name in ("edge.npy", "edge_swap.npy"):
        e = np.load(name).astype(float); f0 = 1.0303e6; t = np.arange(1024)/125e6; per = 1e9/f0
        for i in (0, 1):
            T = []
            for v in e[:, i]:
                w = 2*np.pi*f0*t; c = np.linalg.lstsq(np.column_stack([np.sin(w), np.cos(w), np.sin(3*w), np.cos(3*w), np.ones(1024)]), v, rcond=None)[0]
                T.append(((w + np.arctan2(c[1], c[0]))/(2*np.pi) + .25) % 1 / f0 * 1e9)
            T, V = np.concatenate(T), e[:, i].ravel(); lo = np.median(V[T > .85*per]); hi = np.median(V[(T > .55*per) & (T < .7*per)])
            b = np.arange(per*.25-60, per*.25+100, 1.0); y = (np.array([V[(T >= x) & (T < x+1)].mean() for x in b]) - lo)/(hi - lo)
            k6, k9 = int(np.argmax(y > .6))+1, int(np.argmax(y > .95))+1
            print("%s scope CH%d: 10-90%% %.1f ns, overshoot %.0f%%" % (name, i+1, np.interp(.9, y[:k9], b[:k9]) - np.interp(.1, y[:k6], b[:k6]), 100*(y.max()-1)))
