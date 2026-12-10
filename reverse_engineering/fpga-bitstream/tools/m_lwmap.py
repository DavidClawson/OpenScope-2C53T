#!/usr/bin/env python3
"""m_lwmap.py — long-wire (LW) netlist completion via electrical-net union-find.

Implements the M16 model (apicula doc/longwires.md + bitstream cross-check)
as a graph over global wire names R{row+1}C{col+1}_{local}:

  HARD edges (always):
    - segment lb-node:  {LB{idx}1 @ cols min_x..max_x × rows} ∪ {LBO{idx//4} @ (x, rows)}
      (nextpnr arch_gen's add_node, verbatim)
    - segment lt-node:  {top_wire@(x,top_row), bottom_wire@(x,bottom_row)} ∪
      {LT0{1+(idx//4)*3} @ (x, rows)}
    - bus->vertical hardwire (--bus, default on): SS00/SS40 @ gate-row tile
      <-> the segment's top/bottom wire, per the col%4 rule the doc says is
      hard-wired (no pip). Tagged 'hw' in the report.

  SOFT edges (fuse-verified, exact bitset match, mirrors gowin_unpack):
    - any pip among LW-family wires (LB*/LT??/SS??/LBO*/GT??/GBO*) whose
      bits are ALL set in the bitstream, e.g. LBO0<-LT01, LT02<-SS00,
      GBO0<-GT00, LT00<-SS00, LT10<-B6 ...

  Then per component:
    - exactly one distinct driven member  -> RESOLVED: emit
      `assign <undriven member> = <driver>;` into the completion netlist
    - >1 distinct driven member           -> AMBIGUOUS (report, no emit)
    - none                                -> UNRESOLVED (report boundary:
      the soft/hw edges that touch it)

Usage:
  python3 m_lwmap.py [--net scope_unpacked_m15.v] [--no-bus] [--out suffix]
Writes:
  work/stock/<stem><suffix>.v   completed netlist (original + assigns)
  work/stock/lwmap_report.json  components, decisions, edges
"""
import argparse
import importlib.resources
import json
import os
import re
import sys
from collections import defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from apycula.chipdb import load_chipdb
from apycula.bslib import read_bitstream
from apycula import chipdb

HERE = os.path.dirname(os.path.abspath(__file__))
WORK = os.path.join(HERE, "..", "work", "stock")
LWFAM = re.compile(r"^(LB\d\d|LT\d\d|SS\d\d|LBO\d|GT\d\d|GBO\d|GB\d0)$")
# clock-infrastructure sources are TB-driven in every harness in this project
# (GB taps are force-driven; spines/primary-clocks sit above them) — count
# them as driven when judging a component's external driver set.
CLOCKISH = re.compile(r"_(SPINE\d+|[A-Z]+BDCLK\d+|LWT\d+|LWSPINE\w*|P\d{2}[A-Z]"
                      r"|TRPLL\d+CLK\d+|HCLK\d+)$")


class UF:
    def __init__(self):
        self.p = {}

    def find(self, x):
        self.p.setdefault(x, x)
        r = x
        while self.p[r] != r:
            r = self.p[r]
        while self.p[x] != r:
            self.p[x], x = r, self.p[x]
        return r

    def union(self, a, b):
        ra, rb = self.find(a), self.find(b)
        if ra != rb:
            self.p[rb] = ra


def gname(col, row, local):
    return f"R{row + 1}C{col + 1}_{local}"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--net", default="scope_unpacked_m15.v")
    ap.add_argument("--no-bus", action="store_true",
                    help="skip the hard-wired bus<->vertical edges")
    ap.add_argument("--out", default="_lw", help="output netlist suffix")
    args = ap.parse_args()

    net_path = os.path.join(WORK, args.net)
    txt = open(net_path).read()

    # ---- netlist driver knowledge (reuse m_cone's parser) ----
    import m_cone
    nl = m_cone.Netlist(net_path)
    declared = set(re.findall(r"^wire (\S+);", txt, re.M)) | nl.module_ports

    def has_driver(net):
        r = nl._find(net)
        if nl.producers.get(r):
            return True
        for dst, sroot, src in nl.assign_by_dst.get(r, ()):
            if not is_literal(src):
                return True
        return False

    from m_census import is_literal

    with importlib.resources.path("apycula", "GW1N-2.msgpack.xz") as path:
        db = load_chipdb(path)
    bitmap, _, _, _ = read_bitstream(os.path.join(WORK, "scope.fs"))
    bm = chipdb.tile_bitmap(db, bitmap)

    uf = UF()
    edges = []          # (kind, a, b) for the report
    skipped = 0

    def add_edge(kind, a, b):
        if a not in declared or b not in declared:
            return False
        uf.union(a, b)
        edges.append((kind, a, b))
        return True

    # ---- hard: segment nodes (arch_gen model) ----
    for (grow, x, idx), seg in db.segments.items():
        lb = []
        for row in range(seg["min_y"], seg["max_y"] + 1):
            for col in range(seg["min_x"], seg["max_x"] + 1):
                lb.append(gname(col, row, f"LB{idx}1"))
            lb.append(gname(x, row, f"LBO{idx // 4}"))
        first = True
        for m in lb:
            if m not in declared:
                skipped += 1
                continue
            if first:
                uf.find(m)
                first = False
            else:
                uf.union(lb[0], m)
                edges.append(("seg-lb", lb[0], m))
        lt = [gname(x, seg["top_row"], seg["top_wire"]),
              gname(x, seg["bottom_row"], seg["bottom_wire"])]
        drop = f"LT0{1 + (idx // 4) * 3}"
        for row in range(seg["min_y"], seg["max_y"] + 1):
            lt.append(gname(x, row, drop))
        first = True
        for m in lt:
            if m not in declared:
                skipped += 1
                continue
            if first:
                uf.find(m)
                first = False
            else:
                uf.union(lt[0], m)
                edges.append(("seg-lt", lt[0], m))

    # ---- hard: bus <-> vertical at gate rows (col%4 rule, doc §B) ----
    if not args.no_bus:
        for (grow, x, idx), seg in db.segments.items():
            for row, wire in ((seg["top_row"], seg["top_wire"]),
                              (seg["bottom_row"], seg["bottom_wire"])):
                for bus in ("SS00", "SS40"):
                    add_edge("hw-bus", gname(x, row, bus), gname(x, row, wire))

    # ---- soft: fuse-verified LW pips ----
    n_soft = 0
    for r in range(db.rows):
        for c in range(db.cols):
            try:
                t = bm[(r, c)]
            except KeyError:
                continue
            td = db[r, c]
            for dest, srcs in td.pips.items():
                if not (LWFAM.match(dest) or any(LWFAM.match(s) for s in srcs)):
                    continue
                for s, bits in srcs.items():
                    if not bits:
                        continue
                    used = {(rr, cc) for rr, cc in bits if t[rr][cc] == 1}
                    if used and used == {(rr, cc) for rr, cc in bits}:
                        if add_edge("pip", gname(c, r, dest), gname(c, r, s)):
                            n_soft += 1

    # ---- components & decisions ----
    comps = defaultdict(list)
    for net in sorted(declared):
        if LWFAM.match(net.rsplit("_", 1)[-1]):
            comps[uf.find(net)].append(net)

    resolved, ambiguous, unresolved = [], [], []
    emits = []
    member_set = {m for mem in comps.values() for m in mem}
    for root, members in sorted(comps.items()):
        ms = set(members)
        external = set()     # distinct driver sources OUTSIDE the component
        driven_ext = set()   # ...that are actually driven (or constants/insts)
        any_driven = False
        for m in members:
            if not has_driver(m):
                continue
            any_driven = True
            r = nl._find(m)
            for t, n, p in nl.producers.get(r, ()):
                eid = f"inst:{n}.{p}"
                external.add(eid)
                driven_ext.add(eid)           # an instance output IS a driver
            for dst, sroot, src in nl.assign_by_dst.get(r, ()):
                if is_literal(src):
                    external.add(src)
                    driven_ext.add(src)       # a constant IS a driver
                elif src in ms or uf.find(src) == root:
                    pass                      # internal chain link
                else:
                    external.add(src)
                    if has_driver(src) or CLOCKISH.search(src):
                        driven_ext.add(src)
        undriven = [m for m in members if not has_driver(m)]
        if len(driven_ext) == 1:
            drv_net = next(m for m in members if has_driver(m))
            ext = next(iter(driven_ext))
            resolved.append({"external_driver": ext, "drv_net": drv_net,
                             "members": len(members), "aliases": undriven})
            for m in undriven:
                emits.append(f"assign {m} = {drv_net};")
        elif len(driven_ext) > 1:
            ambiguous.append({"external": sorted(external),
                              "members": members})
        else:
            touch = [e for e in edges if uf.find(e[1]) == root
                     or uf.find(e[2]) == root]
            unresolved.append({"members": members, "touching_edges": touch[:12]})

    # ---- emit ----
    stem = os.path.splitext(args.net)[0]
    out_path = os.path.join(WORK, stem + args.out + ".v")
    body = txt.replace("endmodule", "\n".join(emits) + "\nendmodule", 1) \
        if emits else txt
    with open(out_path, "w") as f:
        f.write(body)

    report = {
        "net": args.net, "out": out_path,
        "components": len(comps), "resolved": len(resolved),
        "ambiguous": len(ambiguous), "unresolved": len(unresolved),
        "soft_pip_edges": n_soft, "skipped_unknown_wires": skipped,
        "resolved_detail": resolved,
        "ambiguous_detail": ambiguous,
        "unresolved_detail": unresolved,
    }
    rpath = os.path.join(WORK, "lwmap_report.json")
    with open(rpath, "w") as f:
        json.dump(report, f, indent=1, default=str)

    print(f"components: {len(comps)}  resolved: {len(resolved)}  "
          f"ambiguous: {len(ambiguous)}  unresolved: {len(unresolved)}")
    print(f"soft pip edges: {n_soft}  emitted aliases: {len(emits)}")
    for res in resolved:
        print(f"  RESOLVED ext={res['external_driver']} members={res['members']} "
              f"aliases={len(res['aliases'])}")
    for amb in ambiguous:
        print(f"  AMBIGUOUS {amb.get('drivers', amb)} "
              f"members={len(amb.get('members', []))}")
    print(f"wrote {out_path} and {rpath}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
