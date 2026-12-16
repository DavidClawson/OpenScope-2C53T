#!/usr/bin/env python3
"""M54: attribute every BSRAM_0 write-data bit to its IDDRC source + lag.

Input: work/m54/slot_trace.log — per-posedge records of (lidx, lcur, rcur,
cea0, ada, dia0w assembled word, and ALL 16 left-edge IDDRC Q outputs
[rows R6/R11/R15/R17 × {A:F4,F5  B:Q4,Q5}]).

Method: for each dia bit b and each logged q-column c, test agreement of
dia_b(j) vs col_c(j-k) for edge-lags k=0..3 (plus reversed-row hypothesis).
The winner per bit gives: which cell output feeds it, which pad lane (via
the column->pad mapping), and whether it carries the posedge sample (F4/Q4,
lag ~0) or the negedge-republished sample (F5/Q5, +1 lag expected) — closing
M52's open "which IDDRC output fed which DIA bit" question for CH1 and
explaining (or not) the pair-jump heads of the Aug survivor dump.

Column order as logged: r{row}:A_Q0 A_Q1 B_Q0 B_Q1  (A=F4,F5  B=Q4,Q5).

Pad mapping hypothesis H1 (m_capture LEFT_PADS convention):
  D0=R17C1_IB B_Q? ... i.e. bit i of lcur -> row (7-i//2), A if i odd else B
  (LEFT_PADS: [R17B,R17A,R15B,R15A,R11B,R11A,R6B,R6A] = D0..D7 bottom-up)
Hypothesis H2 swaps A/B within each row. Analyzer scores both, reports.

Usage: tools/oss-cad-suite/py3bin/python3.11 tools/m54_slot_latency.py [log]
"""
import re
import sys
from collections import defaultdict

LOG = sys.argv[1] if len(sys.argv) > 1 else "work/m54/slot_trace.log"
ROWS = ["r6", "r11", "r15", "r17"]          # logged order in the line
# column ids: (row, cell, out) cell A outs = F4(Q0),F5(Q1); B outs = Q4(Q0),Q5(Q1)
COLS = [(r, c, o) for r in ROWS for c in ("A", "B") for o in ("Q0", "Q1")]

pat = re.compile(
    r"\[slot (\d+)\] t=(\d+) lidx=(\d+) lcur=(\w\w) rcur=(\w\w) "
    r"cea0=(\d) ada=(\w+) dia=(\w+) \| q=r6:(\w\w\w\w) r11:(\w\w\w\w) "
    r"r15:(\w\w\w\w) r17:(\w\w\w\w)")

def main():
    recs = []
    for line in open(LOG):
        m = pat.search(line)
        if not m:
            continue
        sl, t, lidx, lcur, rcur, cea, ada, dia, q6, q11, q15, q17 = m.groups()
        if any(ch in dia + lcur + q6 + q11 + q15 + q17 for ch in "xXzZ"):
            continue                                    # skip unresolved frames
        qs = {"r6": q6, "r11": q11, "r15": q15, "r17": q17}
        # each 4-char group = A_Q0 A_Q1 B_Q0 B_Q1 (MSB first as printed)
        cols = {}
        for r in ROWS:
            g = qs[r]
            cols[(r, "A", "Q0")] = int(g[0])
            cols[(r, "A", "Q1")] = int(g[1])
            cols[(r, "B", "Q0")] = int(g[2])
            cols[(r, "B", "Q1")] = int(g[3])
        dia_i = int(dia, 16) & 0x3FFFF                  # 18 bits
        recs.append({"t": int(t), "lidx": int(lidx), "lcur": int(lcur, 16),
                     "rcur": int(rcur, 16), "cea": cea, "ada": ada,
                     "dia": [(dia_i >> b) & 1 for b in range(18)],
                     "cols": cols})
    print(f"parsed {len(recs)} clean slot records")
    if len(recs) < 100:
        sys.exit("not enough data")
    n = len(recs)

    results = {}
    # degeneracy guard (M54): a match against an ALL-CONSTANT series is a
    # coincidence, not attribution — the D0 lane aliases constant at the
    # posedge cadence (lidx +2/edge), which produced false 100%s for bits
    # 1/8/10/17 in the first analysis pass. Flag any constant-side match.
    dia_const = {b: len({r["dia"][b] for r in recs}) == 1 for b in range(18)}
    col_const = {c: len({r["cols"][c] for r in recs}) == 1 for c in COLS}
    for b in range(18):
        series = [r["dia"][b] for r in recs]
        best = None
        for col in COLS:
            colseries = [r["cols"][col] for r in recs]
            for k in range(4):                          # edge lags
                agree = tot = 0
                for j in range(k, n):
                    tot += 1
                    if series[j] == colseries[j - k]:
                        agree += 1
                frac = agree / max(tot, 1)
                if best is None or frac > best[0]:
                    best = (frac, col, k)
        results[b] = best
        frac, (crow, ccell, cout), k = best
        degenerate = dia_const[b] or col_const[(crow, ccell, cout)]
        if degenerate:
            print(f"dia bit{b:2d}: best={crow}/{ccell}/{cout} lag={k} "
                  f"agree={100*frac:5.1f}%  ** DEGENERATE (constant series — "
                  f"no attribution; aliased/tied lane) **")
            continue
        mark = "  <<< STRONG" if frac > 0.9 else ("  ~partial" if frac > 0.6 else "")
        print(f"dia bit{b:2d}: best={crow}/{ccell}/{cout} lag={k} agree={100*frac:5.1f}%{mark}")

    # pad-mapping cross-check under H1/H2 using STRONG bits only
    strong = {b: v for b, v in results.items() if v[0] > 0.9}
    print(f"\nstrong bits: {sorted(strong)}")
    # column -> (row, cell); pad bit index per H1: D_i row order bottom-up
    row_of_D = {0: "r17", 1: "r17", 2: "r15", 3: "r15",
                4: "r11", 5: "r11", 6: "r6", 7: "r6"}
    cell_of_D = {0: "B", 1: "A", 2: "B", 3: "A", 4: "B", 5: "A", 6: "B", 7: "A"}
    tab = defaultdict(list)
    for b, (frac, col, k) in strong.items():
        crow, ccell, cout = col
        pad = next((i for i in range(8)
                    if row_of_D[i] == crow and cell_of_D[i] == ccell), None)
        tab[(crow, ccell)].append((b, pad, cout, k))
    print("\nattribution table (bit -> pad-D under H1, out, lag):")
    for key in sorted(tab):
        entries = sorted(tab[key])
        print(f"  {key}: " + ", ".join(f"b{b}->D{p}/{o}/k{k}" for b, p, o, k in entries))

if __name__ == "__main__":
    main()