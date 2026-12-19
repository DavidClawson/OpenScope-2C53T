#!/usr/bin/env python3
"""M52: classify every BSRAM write-data lane as DRIVEN or FLOATING in the
stock flat netlist — backwards BFS through assign edges + cell output pips.

Why: M51's first CH2 capture wrote 256 words whose upper nibbles carried
z. Static chase showed the suspect chains end at nets with NO driver
(R1C20_Q4/Q5 corner stubs, R10C18_F0). But the CH1 dump is clean with bit17
CONSTANTLY 0 — so the two buffers' upper-lane plumbing differs somewhere.
Context: right-edge ADC bus has 7 DDR pads vs left's 8; an 18-bit word needs
9 lanes/phase — some upper bits may be genuine design holes, not sim bugs.
That distinction decides whether rtl/adc_front.v models them as tie-offs or
the harness must force steering state.

Method per seed net: BFS upstream (assigns + any cell output port incl. the
IDDRC class m51b originally missed) until every frontier branch terminates
at (a) a cell-driven net -> record DRIVER TYPE+INSTANCE, (b) a constant, or
(c) nothing (FLOAT). Depth-capped, cycle-safe. Prints one row per seed:
terminal classification histogram + first few concrete terminals.

Seeds: DIA10..DIA17 pin nets of BSRAM_0 and BSRAM_3 (alias nets resolved
through bsram_alias_map.json the same way m_capture's harness does).

Usage: tools/oss-cad-suite/py3bin/python3.11 tools/m52_lane_liveness.py
       [--depth N] [--json out.json]
"""
import argparse
import json
import os
import re
from collections import defaultdict, deque

HERE = os.path.dirname(os.path.abspath(__file__))
NET = os.path.join(HERE, "..", "work", "stock", "scope_unpacked_m22_flat.v")
AMAP = os.path.join(HERE, "m5", "bsram_alias_map.json")

CONST = {"VCC", "VSS", "GND", "VDD", "1'b0", "1'b1"}
norm = lambda w: w[1:] if w.startswith("`") else w

# FULL output-pin table (m51b's lacked IDDRC — fixed here once and for all)
OUTPINS = {
    "IBUF": ("O",), "IOBUF": ("O",), "LUT4": ("F",), "MUX2": ("O",),
    "ALU": ("SUM", "COUT"), "DFF": ("Q",), "DFFE": ("Q",), "DFFC": ("Q",),
    "DFFCE": ("Q",), "DFFRE": ("Q",), "DFFPE": ("Q",), "DFFSE": ("Q",),
    "DFFR": ("Q",), "DFFP": ("Q",), "DFFN": ("Q",), "DL": ("Q",),
    "DLCE": ("Q",), "DLE": ("Q",), "TLS": ("O",), "BUFG": ("O",),
    "ODDRC": ("Q0", "Q1"), "IDDRC": ("Q0", "Q1"), "GSR": ("GLOBAL_SET_ROUTER",),
    "RAM16SDP4": ("DO", "DOA", "DOB"), "RAM16S4": ("DO",),
}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--depth", type=int, default=20)
    ap.add_argument("--json", default=None)
    args = ap.parse_args()

    txt = open(NET).read()
    alias = {a: norm(b) for a, b in re.findall(r"^`define\s+(\S+)\s+(\S+)", txt, re.M)}

    def resolve(w, seen=0):
        w = norm(w)
        while w in alias and seen < 8:
            w = norm(alias[w]); seen += 1
        return w

    assign_src = defaultdict(list)     # dst -> [srcs]
    for d, s in re.findall(r"^assign\s+(\S+)\s*=\s*(\S+?);", txt, re.M):
        assign_src[resolve(d)].append(resolve(s))

    insts = {}
    for b in re.split(r"\n(?=[A-Z][A-Z0-9]+ \S+ \()", txt):
        m = re.match(r"([A-Z][A-Z0-9]*) (\S+) \(", b)
        if m:
            insts[m.group(2)] = {"type": m.group(1),
                                 "conns": dict((p, resolve(v)) for p, v in
                                               re.findall(r"\.(\w+)\(([^)]*)\)", b))}
    drv = defaultdict(list)            # net -> [(type, inst)]
    for n, c in insts.items():
        for p in OUTPINS.get(c["type"], ()):
            w = c["conns"].get(p)
            if w and w not in CONST:
                drv[w].append((c["type"], n))

    amap = json.load(open(AMAP)) if os.path.exists(AMAP) else {}

    def terminals(seed, max_report=3):
        """BFS upstream; classify every dead-end branch."""
        q = deque([(seed, 0)])
        seen = {seed}
        terms = defaultdict(list)      # class -> [net,...]
        floaters = []
        while q:
            net, d = q.popleft()
            if net in CONST:
                terms["const:" + net].append(net)
                continue
            drivers = drv.get(net, [])
            srcs = assign_src.get(net, [])
            if drivers:
                for t, n in drivers:
                    terms[f"DRV:{t}"].append(n)
                    if len(terms[f"DRV:{t}"]) <= max_report:
                        pass  # keep names for reporting
                continue           # cell-driven: terminal for liveness purposes
            if not srcs:
                floaters.append((net, d))
                continue
            if d >= args.depth:
                terms["DEPTH-CAP"].append(net)
                continue
            for s in srcs:
                if s not in seen:
                    seen.add(s); q.append((s, d + 1))
        return terms, floaters

    # seeds: DIA10..17 of both scope buffers, alias-resolved like the harness
    seeds = []
    for buf in ("BSRAM_0", "BSRAM_3"):
        body = re.search(rf"\nBSRAM {buf} \((.*?)\);", txt, re.S).group(1)
        pins = dict(re.findall(r"\.(\w+)\(([^)]*)\)", body))
        for i in range(4, 18):
            pn = resolve(pins[f"DIA{i}"])
            real = amap.get(pn, pn)
            kind = "alias->" + real if real != pn else "direct"
            seeds.append((f"{buf}.DIA{i}", pn, real, kind))

    results = {}
    print(f"{'pin':16s} {'netlist pin':30s} {'verdict':10s} terminals")
    print("-" * 100)
    for label, pn, real, kind in seeds:
        # effective simulated value comes from the REAL wire (harness forces
        # alias <- real); classify the real wire, note alias float separately
        terms, floats = terminals(real)
        cls = sorted(terms.keys())
        verdict = "FLOAT" if (floats and not any(c.startswith("DRV") for c in cls)) else \
                ("MIXED" if floats and any(c.startswith("DRV") for c in cls) else "DRIVEN")
        tstr = ", ".join(f"{c}({len(terms[c])})" for c in cls) or "-"
        fl = f" +FLOAT[{','.join(n for n,_ in floats[:3])}]" if floats else ""
        print(f"{label:16s} {pn:30s} {verdict:10s} {tstr}{fl}")
        results[label] = {"pin_net": pn, "real": real, "verdict": verdict,
                          "terminals": {c: terms[c][:4] for c in cls},
                          "floaters": [n for n, _ in floats]}
    if args.json:
        json.dump(results, open(args.json, "w"), indent=1)
        print(f"\nwrote {args.json}")


if __name__ == "__main__":
    main()