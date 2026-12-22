import json, numpy as np
d = json.load(open("sweep.json")); dB = lambda x: 20*np.log10(x)
# the two untriggered points, retaken with the level on the signal (offlevel.log, 6 records each)
fix = {(.5, .103): (13.21/13.405, 13.15/13.81), (.5, 59.3): (12.06/13.405, 11.43/13.81)}
combos = (("E",0),("E",1),("D",2),("D",3),("ctl",4),("A",5),("A",6),("B",7),("B",8))
worst = 1.10/.95        # generator +10 % at the top, -5 % at 1 MHz (manual: +-5 % < 10 MHz, +-10 % above)
T = {}
for i, c in enumerate(("ch1", "ch2")):
    for g, r in combos:
        ref = np.mean([x[c][0] for x in d if x["g"]==g and x["r"]==r and x["f"]==1.03 and x["code"]==4])
        pts = sorted({x["f"]: x[c][0]/ref for x in d if x["g"]==g and x["r"]==r and x["code"]==(7 if x["f"]<1 else 4)}.items())
        T[c, r] = [(f, dB(v)) for f, v in pts]
        f, y = map(np.array, zip(*T[c, r])); hi = f > 25
        def cross(lim):
            k = np.flatnonzero(hi & (y < lim));
            if not len(k): return ">59.3"
            k = k[0]; return "%.1f" % np.interp(-lim, [-y[k-1], -y[k]], [f[k-1], f[k]])
        print("%s r%d  50 MHz %+.2f dB  59.3 MHz %+.2f dB  -3 dB at %s  worst case %s  peak %+.2f dB at %.1f MHz" % (c, r, np.interp(50, f, y), y[-1], cross(-3), cross(-3 + dB(worst)), y.max(), f[y.argmax()]))
print("worst-case generator error %.2f dB" % dB(worst)); print("r5 at 0.5 V, retaken:", {k: ["%+.2f" % dB(q) for q in v] for k, v in fix.items()})
json.dump({"%s_r%d" % k: v for k, v in T.items()}, open("response_db.json", "w"), indent=0)
print("res max in sweep (excluding the two):", max(max(x["ch1"][1], x["ch2"][1]) for x in d if not (x["g"]=="ctl" and x["r"]==5 and x["f"] in (.103, 59.3))), "points", len(d))
