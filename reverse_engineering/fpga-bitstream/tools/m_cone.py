#!/usr/bin/env python3
"""m_cone.py — backward driver-cone analysis of an unpacked netlist.

Answers: "what dead (undriven) nets live inside the cone of a given
observable?" — the prerequisite for prioritising netlist completion work
(see m_census.py for the whole-design census; M11 census background in
docs/06-progress-log.md).

Traces producers backwards through instance output ports, assigns and alias
chains (`define). Dead ends (nets with no producer, excluding constant
literals) are grouped by naming family. Flops ARE descended into (their D /
CE / CLEAR / CLK pins matter for "what feeds this state").

Usage:
  python3 m_cone.py <root-net> [<root2> ...]     # explicit roots
  python3 m_cone.py --preset spi                 # M8-M12 observables
Presets: spi, armflops, gate40, gate10, so, rearm
"""
import os
import re
import sys
from collections import defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from m_census import OUTPUT_PORTS, family, norm, is_literal, HERE

DEFAULT_NET = os.path.join(HERE, "..", "work", "stock", "scope_unpacked.v")

PRESETS = {
    # M11/M12 observables
    "spi": ["R16C9_Q0", "R16C9_Q1", "R16C9_Q2"],          # SPI bit-counter flops
    "armflops": ["R13C8_Q4", "R14C8_Q2", "R15C9_Q0", "R15C9_Q2", "R14C9_Q3"],
    "gate40": ["R4C13_F7"],                                 # GB40 write-gate LUT out
    "gate10": ["R4C13_F1"],                                 # GB10 fabric gate LUT out
    "so": ["R19C5_B5"],                                     # IOBUF.B -> SO pad
    "rearm": ["R6C16_F7"],                                  # capture re-arm AND out
}


def _split_ports(v):
    """Split a port connection value into net tokens, dropping Verilog literals."""
    v = re.sub(r"\d*'[hbdHBDoOaAxXzZ][0-9a-fA-FxXzZ_]+", " ", v)
    return [norm(x) for x in re.findall(r"[`\w]+", v)]


class Netlist:
    def __init__(self, path):
        txt = open(path).read()
        # module ports are driven by the testbench environment — never "dead"
        self.module_ports = set()
        m = re.search(r"module top\((.*?)\);", txt, re.S)
        if m:
            self.module_ports = {p.strip() for p in m.group(1).split(",")}
        for kw in ("input", "output", "inout"):
            self.module_ports |= set(re.findall(rf"^{kw} (\S+);", txt, re.M))
        # alias collapse (union-find over `define pairs)
        self.parent = {}
        for a, b in re.findall(r"^`define\s+(\S+)\s+(\S+)", txt, re.M):
            self._union(norm(a), norm(b))
        # instances: name -> (type, {port: [nets]})
        self.by_name = {}
        # producers indexed by ALIAS-ROOTED net (built after all unions)
        self.producers = defaultdict(list)   # root(net) -> [(type, inst, outport)]
        self.assigns = []                    # (dst_root, dst, [src_roots], src)
        self.consumers = defaultdict(list)   # net -> [(type, inst, port)]
        raw_insts = re.findall(
            r"^([A-Z][A-Z0-9_]*)\s+(\S+)\s*\((.*?)\);", txt, re.S | re.M)
        for t, n, body in raw_insts:
            ports = {}
            for p, v in re.findall(r"\.(\w+)\(([^)]*)\)", body):
                parts = [x for x in _split_ports(v) if x]
                if parts:
                    ports[p] = parts
            self.by_name[n] = (t, ports)
        # consumes/produce indexes need final union-find, so do unions first:
        for a, b in re.findall(r"^`define\s+(\S+)\s+(\S+)", txt, re.M):
            pass  # already unioned above
        for t, n, ports in [(t, n, self.by_name[n][1]) for t, n in
                            ((t, n) for t, n, _ in raw_insts)]:
            outs = OUTPUT_PORTS.get(t, set())
            for p, nets in ports.items():
                for net in nets:
                    r = self._find(net)
                    if p in outs:
                        self.producers[r].append((t, n, p))
                    else:
                        self.consumers[net].append((t, n, p))
        self.constants = {}   # net -> literal value (VCC/VSS etc.)
        for d, s in re.findall(r"^assign\s+(\S+)\s*=\s*(\S+?);", txt, re.M):
            d, s = norm(d), norm(s)
            if is_literal(s):
                self.constants[d] = s
                continue
            self.assigns.append((self._find(d), d, self._find(s), s))
            self.consumers[s].append(("assign", d, "="))
        # group assigns by dst root for fast lookup
        self.assign_by_dst = defaultdict(list)
        for droot, dst, sroot, src in self.assigns:
            self.assign_by_dst[droot].append((dst, sroot, src))

    def _find(self, x):
        self.parent.setdefault(x, x)
        while self.parent[x] != x:
            self.parent[x] = self.parent[self.parent[x]]
            x = self.parent[x]
        return x

    def _union(self, a, b):
        ra, rb = self._find(a), self._find(b)
        if ra != rb:
            self.parent[rb] = ra

    def drv(self, net):
        """Sources driving `net`: producer outputs + assigns whose dst == net."""
        r = self._find(net)
        out = list(self.producers.get(r, []))
        for dst, sroot, src in self.assign_by_dst.get(r, ()):
            out.append(("assign", dst, src))
        return out

    def cone(self, roots):
        cells = set()
        dead = {}
        stack = [self._find(r) for r in roots]
        seen = set()
        while stack:
            net = stack.pop()
            if net in seen:
                continue
            seen.add(net)
            prods = self.drv(net)
            if not prods:
                if net in self.module_ports or is_literal(net) or net in self.constants:
                    continue    # TB-driven pad or tied constant — not a gap
                orig = next((o for o in roots if self._find(o) == net), net)
                dead[net] = orig
                continue
            for t, n, p in prods:
                if t == "assign":
                    stack.append(self._find(p))
                    continue
                cells.add((t, n))
                _, ports = self.by_name[n]
                outs = OUTPUT_PORTS.get(t, set())
                for port, nets in ports.items():
                    if port in outs:
                        continue
                    for snet in nets:
                        stack.append(self._find(snet))
        return cells, dead


def main():
    args = sys.argv[1:]
    preset = None
    if args and args[0] == "--preset":
        preset = args[1]
        args = args[2:]
    roots = list(PRESETS.get(preset, [])) if preset else []
    roots += args
    if not roots:
        print(__doc__)
        return 1
    nl = Netlist(DEFAULT_NET)
    cells, dead = nl.cone(roots)
    print(f"cone roots: {roots}")
    print(f"cells visited: {len(cells)}")
    by_type = defaultdict(int)
    for t, n in cells:
        by_type[t] += 1
    print("by type:", dict(sorted(by_type.items(), key=lambda kv: -kv[1])))
    fam_count = defaultdict(list)
    for net, orig in dead.items():
        fam_count[family(net)].append((net, orig))
    print(f"\ndead-end nets in cone: {len(dead)}")
    for f in sorted(fam_count, key=lambda f: -len(fam_count[f])):
        items = fam_count[f]
        ex = ", ".join(n for n, _ in items[:6])
        print(f"  {f:22s} {len(items):4d}   e.g. {ex}")
    print("\ndead net <- (why: root) | consumers:")
    for net, orig in sorted(dead.items()):
        cons = nl.consumers.get(net, [])
        cs = ", ".join(f"{t}.{n}.{p}" for t, n, p in cons[:3])
        print(f"  {net:26s} root={orig:20s} <- [{cs}]")
    return 0


if __name__ == "__main__":
    sys.exit(main())
