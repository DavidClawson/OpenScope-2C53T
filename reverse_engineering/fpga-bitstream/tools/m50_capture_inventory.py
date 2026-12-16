#!/usr/bin/env python3
"""M50/S3 kickoff: inventory the capture path from the canonical netlist.

Purpose: lay the factual groundwork for rtl-side S3 (clean-RTL IDDRC front
end + BSRAM write path). Three tables, no guessing:

  1. DDR IO census — every IDDRC/ODDRC instance with its D/CLK/CLEAR nets
     resolved one level (driver cell type+inst, or top-level input/pad net).
  2. BSRAM port census — per BSRAM instance, the local portmap grouped by
     functional prefix (write data DIA*, write address ADA*, controls, read
     ports), each net resolved one level; macro-internal gaps flagged
     (bsram_alias_map.json territory, not re-derived here).
  3. Counter candidates — flops whose Q drives (directly or via one
     assign/alias hop) any ADA*/DIA*-adjacent write-port net, plus their own
     CLK/CE/LSSR nets. Localization across tiles is NOT attempted here (that's
     m44's job); one-hop structural resolution only, honestly labeled.

Output: stdout table; archive with `tee work/m50_capture_inventory.txt`.
Usage: tools/oss-cad-suite/py3bin/python3.11 tools/m50_capture_inventory.py
"""
import os
import re
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
NET = os.path.join(HERE, "..", "work", "stock", "scope_unpacked_m22_flat.v")

CONST = {"VCC", "VSS", "GND", "VDD"}
norm = lambda w: w[1:] if w.startswith("`") else w


def main():
    txt = open(NET).read()

    # --- aliases (`define) and routing assigns (one hop each) ----------------
    alias = {}
    for a, b in re.findall(r"^`define\s+(\S+)\s+(\S+)", txt, re.M):
        alias[a] = norm(b)

    def resolve(w, seen=0):
        w = norm(w)
        while w in alias and seen < 8:
            w = norm(alias[w]); seen += 1
        return w

    assign_src = {}
    for d, s in re.findall(r"^assign\s+(\S+)\s*=\s*(\S+?);", txt, re.M):
        assign_src[norm(d)] = norm(s)

    # --- instances -------------------------------------------------------------
    insts = {}
    for b in re.split(r"\n(?=[A-Z][A-Z0-9]+ \S+ \()", txt):
        m = re.match(r"([A-Z][A-Z0-9]*) (\S+) \(", b)
        if not m:
            continue
        conns = dict(re.findall(r"\.(\w+)\(([^)]*)\)", b))
        insts[m.group(2)] = {"type": m.group(1), "conns": conns}

    # net -> driver instance (output-port scan)
    OUTPINS = {"IBUF": ("O",), "IOBUF": ("O",), "LUT4": ("F",), "MUX2": ("O",),
               "ALU": ("SUM", "COUT"), "DFF": ("Q",), "DFFE": ("Q",),
               "DFFC": ("Q",), "DFFCE": ("Q",), "DFFRE": ("Q",),
               "DFFPE": ("Q",), "DFFSE": ("Q",), "DFFR": ("Q",),
               "DFFP": ("Q",), "DFFN": ("Q",),
               "IDDRC": ("Q0", "Q1"), "ODDRC": ("Q0", "Q1"),
               "DL": ("Q",), "DLCE": ("Q",), "DLE": ("Q",),
               "TLS": ("O",), "BUFG": ("O",), "GSR": ("GLOBAL_SET_ROUTER",)}
    drv = {}
    for n, c in insts.items():
        for p in OUTPINS.get(c["type"], ()):
            w = resolve(c["conns"].get(p, ""))
            if w and w not in CONST:
                drv.setdefault(w, []).append(n)

    def desc(net):
        w = resolve(net)
        if not w:
            return "-"
        if w in CONST:
            return w
        ds = drv.get(w, [])
        if ds:
            t = insts[ds[0]]["type"]
            more = f" (+{len(ds)-1})" if len(ds) > 1 else ""
            return f"{w} <- {t}:{ds[0]}{more}"
        a = assign_src.get(w)
        if a:
            return f"{w} =assign= {a}"
        return f"{w} [unresolved-local]"

    # --- 1. DDR IO census -------------------------------------------------------
    print("=" * 78)
    print("1. DDR IO census (IDDRC/ODDRC)")
    print("=" * 78)
    ddrs = sorted((n, c) for n, c in insts.items()
                  if c["type"] in ("IDDRC", "ODDRC"))
    for n, c in ddrs:
        cc = {p: desc(v) for p, v in sorted(c["conns"].items())}
        print(f"\n  {c['type']} {n}")
        for p, d in cc.items():
            print(f"      .{p:6s} {d}")

    # --- 2. BSRAM port census ----------------------------------------------------
    print()
    print("=" * 78)
    print("2. BSRAM port census (local portmap only; macro-internal = alias-map)")
    print("=" * 78)
    groups = [("DIA", "write data A"), ("ADA", "write addr A"),
              ("DOA", "read data A"), ("DOB", "read data B"),
              ("DA", "read data?"), ("ABA", "read addr A"), ("ABB", "read addr B")]
    for i in range(4):
        name = f"BSRAM_{i}"
        c = insts.get(name)
        if not c:
            print(f"\n  {name}: NOT FOUND"); continue
        bygrp = defaultdict(list)
        others = []
        for p, v in sorted(c["conns"].items()):
            for pref, label in groups:
                if p.startswith(pref):
                    bygrp[(pref, label)].append((p, v)); break
            else:
                others.append((p, v))
        print(f"\n  {name} ({c['type']}): {len(c['conns'])} local pins")
        for (pref, label), items in sorted(bygrp.items()):
            res = sum(1 for _, v in items if desc(v) != "-")
            sample = ", ".join(p for p, _ in items[:4])
            print(f"    [{label:14s}] {len(items):2d} pins "
                  f"({sample}...) resolved-direct:{res}")
        ctrl = [(p, v) for p, v in others
                if not p.startswith(("DI", "AD", "DO", "AB"))]
        if ctrl:
            print("    controls/other:")
            for p, v in ctrl:
                print(f"      .{p:8s} {desc(v)}")

    # --- 3. counter candidates ----------------------------------------------------
    print()
    print("=" * 78)
    print("3. Write-address counter candidates (flops reaching ADA*/control nets)")
    print("=" * 78)
    # collect nets attached to BSRAM ADA pins + write controls
    targets = set()
    for i in range(4):
        c = insts.get(f"BSRAM_{i}")
        if not c:
            continue
        for p, v in c["conns"].items():
            if p.startswith("ADA") or p in ("CEA", "WREA", "CLKA", "OCEA",
                                             "RSTA", "CSA"):
                targets.add(resolve(v))
    ff_like = ("DFF", "DL")
    hits = defaultdict(list)
    for n, c in insts.items():
        if not c["type"].startswith(ff_like):
            continue
        q = resolve(c["conns"].get("Q", ""))
        if q in targets:
            hits[q].append(n)
    for q, names in sorted(hits.items()):
        for n in names:
            c = insts[n]
            ctl = {p: desc(v) for p, v in sorted(c["conns"].items())
                   if p in ("CLK", "CE", "LSR", "D")}
            print(f"\n  {c['type']} {n}  -> drives {q}")
            for p, d in ctl.items():
                print(f"      .{p:4s} {d}")
    if not hits:
        print("  (no direct flop->ADA hit: counters route across tiles — "
              "follow with m44-style localized tracing)")


if __name__ == "__main__":
    main()
