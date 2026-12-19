#!/usr/bin/env python3
"""M51b: netlist-space backward chase of the BSRAM write-enable cones.

Why: m51's chipdb routing-graph walk reaches the right zones but fans out
(~170 tiles, shared-spine leakage) — good for localization hints, too diffuse
for naming instances. The FLAT netlist carries the logic connectivity
explicitly: every `assign` is a routing/connection edge, every instance port
is a named endpoint. Chase backward through those two edge classes and the
cone collapses to actual cell names.

Seeds (from M50 inventory, one-hop resolved):
  CH1 control : BSRAM_0 .CEA <- R12C2_N21   (known answer must emerge:
                R13C2_LUT4_3 gate / R13C3_Q2 / R13C4_Q2 pair)
  CH2 target  : BSRAM_3 .CEA <- R11C17_N21

Method: iterative BFS over
  (a) assign edges:      dst = src        -> follow src
  (b) instance-output pips: net driven by cell output port -> follow that
      cell's INPUT nets (all ports except its output pin class)
Depth-limited, cycle-safe, every hop labeled. Stalls ("no driver found")
are reported explicitly — flat-netlist routing hides cross-tile mesh
interior, so a stall is expected somewhere and IS the information (it says:
the next hop needs chipdb/graph help, cf. m51).

Usage: tools/oss-cad-suite/py3bin/python3.11 tools/m51b_cea_netlist_chase.py
       [--depth N]
"""
import argparse
import os
import re
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
NET = os.path.join(HERE, "..", "work", "stock", "scope_unpacked_m22_flat.v")

CONST = {"VCC", "VSS", "GND", "VDD"}
norm = lambda w: w[1:] if w.startswith("`") else w

# output pins per cell type (multi-output types listed; chase follows ALL of
# them conservatively — an ALU SUM+COUT pair both count as 'this cell drives')
OUTPINS = {
    "IBUF": ("O",), "IOBUF": ("O",), "LUT4": ("F",), "MUX2": ("O",),
    "ALU": ("SUM", "COUT"), "DFF": ("Q",), "DFFE": ("Q",), "DFFC": ("Q",),
    "DFFCE": ("Q",), "DFFRE": ("Q",), "DFFPE": ("Q",), "DFFSE": ("Q",),
    "DFFR": ("Q",), "DFFP": ("Q",), "DFFN": ("Q",), "DL": ("Q",),
    "DLCE": ("Q",), "DLE": ("Q",), "TLS": ("O",), "BUFG": ("O",),
    "ODDRC": ("Q0",), "IDDRC": ("Q0", "Q1"), "GSR": ("GLOBAL_SET_ROUTER",),
    "RAM16SDP4": ("DO", "DOA", "DOB"), "RAM16S4": ("DO",),
}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--depth", type=int, default=10)
    ap.add_argument("--seed", action="append", default=[],
                    help="extra seed NET[:LABEL], repeatable (runs INSTEAD of defaults)")
    args = ap.parse_args()

    txt = open(NET).read()
    alias = {a: norm(b) for a, b in re.findall(r"^`define\s+(\S+)\s+(\S+)", txt, re.M)}

    def resolve(w):
        w = norm(w)
        seen = 0
        while w in alias and seen < 8:
            w = norm(alias[w]); seen += 1
        return w

    # assign edges (both directions matter: chase follows src of dst=...)
    assign_dst = {}     # dst -> [srcs]
    for d, s in re.findall(r"^assign\s+(\S+)\s*=\s*(\S+?);", txt, re.M):
        assign_dst.setdefault(resolve(d), []).append(resolve(s))

    # instances + driver index (net -> [(type, inst)])
    insts = {}
    for b in re.split(r"\n(?=[A-Z][A-Z0-9]+ \S+ \()", txt):
        m = re.match(r"([A-Z][A-Z0-9]*) (\S+) \(", b)
        if not m:
            continue
        conns = dict((p, resolve(v)) for p, v in
                     re.findall(r"\.(\w+)\(([^)]*)\)", b) if v.strip())
        insts[m.group(2)] = {"type": m.group(1), "conns": conns}

    drv = defaultdict(list)   # net -> [(type, inst)]
    ins_of = defaultdict(list)  # inst -> input nets (all non-output ports)
    for n, c in insts.items():
        outs = set()
        for p in OUTPINS.get(c["type"], ()):
            w = c["conns"].get(p)
            if w and w not in CONST:
                drv[w].append((c["type"], n))
                outs.add(p)
        for p, w in c["conns"].items():
            if p not in outs and w not in CONST:
                ins_of[n].append((p, w))

    if args.seed:
        seeds = []
        for s in args.seed:
            net, _, lab = s.partition(":")
            seeds.append((lab or net, net))
    else:
        seeds = [("CH1 control (expect R13C* gate pair)", "R12C2_N21"),
                 ("CH2 target", "R11C17_N21")]
    for label, seed in seeds:
        print("=" * 72)
        print(f"BACKWARD CHASE: {label}  seed={seed}")
        print("=" * 72)
        q = [(resolve(seed), 0)]
        seen = {resolve(seed)}
        stalled = []
        while q:
            net, d = q.pop(0)
            if d >= args.depth:
                continue
            drivers = drv.get(net, [])
            srcs = assign_dst.get(net, [])
            if not drivers and not srcs:
                if net not in CONST:
                    stalled.append((net, d))
                continue
            for s in srcs:
                tag = f"[d{d}] {net}  =assign=  {s}"
                print("  " + tag)
                if s not in seen:
                    seen.add(s); q.append((s, d + 1))
            for t, n in drivers:
                c = insts[n]
                print(f"  [d{d}] {net}  <- {t}:{n}")
                # flops: follow ONLY the data input (D) — CE/LSSR/etc are
                # parallel cones, not the enable-chain question
                if t.startswith(("DFF", "DL")):
                    pairs = [(p, w) for p, w in ins_of[n] if p == "D"]
                else:
                    pairs = ins_of[n]
                for p, w in pairs:
                    print(f"        .{p:6s} {w}")
                    if w not in seen:
                        seen.add(w); q.append((w, d + 1))
        print(f"  -- stalls at depth<{args.depth} (routing-hidden or constant): "
              f"{len(stalled)}")
        for net, d in sorted(stalled, key=lambda x: x[1])[:12]:
            print(f"     [d{d}] {net}")
        print()


if __name__ == "__main__":
    main()