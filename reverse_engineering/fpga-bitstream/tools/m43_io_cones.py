#!/usr/bin/env python3
"""M43: FPGA-side USART hunt — full IO-cone tracer over the stock netlist.

Agenda #4 (USART2/DMM FPGA-side analysis), step 1: map every IO primitive in
the stock scope image to what its cone actually contains, so we can ask
"does the scope bitstream carry ANY UART-like structure?" without guessing.

Method: build a wire-level graph from scope_unpacked_m22_flat.v
  - assign L = expr : every wire in expr feeds L
  - instance ports  : input-pin wires feed the instance; its output wires
                      (O/Q/F/...) continue the walk (through flops too —
                      clock-domain identity is NOT tracked; caveat noted)
For each IBUF/OBUF/IOBUF, BFS the cone (bounded) and tally endpoint classes
(DFF*, LUT*, MUX2*, ALU, RAM16SDP4, BSRAM, ODDRC, other pads, dangling).

Usage: tools/oss-cad-suite/py3bin/python3.11 tools/m43_io_cones.py [filter]
       (filter = substring of instance name, e.g. R1C11)
"""
import re
import sys
from collections import defaultdict, deque, Counter

NETLIST = "/home/david/projects/fpga/work/stock/scope_unpacked_m22_flat.v"
WIRE_RE = re.compile(r"\b[A-Za-z][A-Za-z0-9_]*\b")


def load():
    txt = open(NETLIST).read()
    insts = {}
    blocks = re.split(r"\n(?=[A-Z][A-Z0-9]+ \S+ \()", txt)
    for b in blocks:
        m = re.match(r"([A-Z][A-Z0-9]+) (\S+) \(", b)
        if not m:
            continue
        t, n = m.groups()
        conns = {k: v.strip() for k, v in re.findall(r"\.(\w+)\(([^)]*)\)", b)}
        insts[n] = {"type": t, "conns": conns}
    assigns = [(l.strip(), r.strip()) for l, r in
               re.findall(r"^assign\s+(\S+)\s*=\s*([^;]+);", txt, re.M)]
    return insts, assigns


class Graph:
    def __init__(self, insts, assigns):
        self.insts = insts
        self.assigns = assigns
        # wire -> consumers: ('i', name, pin) | ('a', lhs)
        self.cons = defaultdict(list)
        for n, d in insts.items():
            for p, v in d["conns"].items():
                if not re.match(r"^[A-Za-z]", v):
                    continue  # literal constant
                self.cons[v].append(("i", n, p))
        for lhs, rhs in assigns:
            for w in set(WIRE_RE.findall(rhs)):
                self.cons[w].append(("a", lhs))

    def out_wires(self, n):
        """output-side wires of an instance (walk-through continuations)"""
        d = self.insts[n]
        t = d["type"]
        if t.startswith("DFF"):
            return [d["conns"]["Q"]] if "Q" in d["conns"] else []
        outs = []
        for p in ("O", "Q", "F", "Q0", "Q1", "SO", "CO", "DO"):
            if p in d["conns"]:
                v = d["conns"][p]
                if re.match(r"^[A-Za-z]", v):
                    outs.append(v)
        return outs

    def cone(self, start, max_depth=30):
        seen = {start}
        q = deque([(start, 0)])
        ends = Counter()
        samples = defaultdict(list)
        while q:
            w, d = q.popleft()
            for item in self.cons.get(w, ()):
                if item[0] == "a":
                    lhs = item[1]
                    if lhs not in seen:
                        seen.add(lhs)
                        q.append((lhs, d + 1))
                else:
                    _, n, pin = item
                    t = self.insts[n]["type"]
                    key = t if not t.startswith("DFF") else "FLOP*"
                    ends[key] += 1
                    if len(samples[key]) < 4:
                        samples[key].append(f"{n}.{pin}")
                    if d < max_depth:
                        for ow in self.out_wires(n):
                            if ow not in seen:
                                seen.add(ow)
                                q.append((ow, d + 1))
        return ends, samples


def main():
    filt = sys.argv[1] if len(sys.argv) > 1 else ""
    insts, assigns = load()
    g = Graph(insts, assigns)
    io_names = sorted(n for n, d in insts.items()
                      if d["type"] in ("IBUF", "OBUF", "IOBUF") and filt in n)
    print(f"=== IO cone report ({len(io_names)} primitives)"
          + (f" filter={filt}" if filt else ""))
    for n in io_names:
        d = insts[n]
        t, conns = d["type"], d["conns"]
        if t == "IBUF":
            starts = [conns.get("O", "")]
        elif t == "OBUF":
            starts = [conns.get("I", "")]
        else:  # IOBUF: fabric-in side from I/T, pad-out side from O
            starts = [conns.get("I", ""), conns.get("T", ""), conns.get("O", "")]
        starts = [s for s in starts if re.match(r"^[A-Za-z]", s)]
        total = Counter()
        samp = defaultdict(list)
        for s in starts:
            e, sm = g.cone(s)
            total += e
            for k, v in sm.items():
                samp[k].extend(v)
        dead = "DANGLING" if not total else ""
        print(f"  {n:22s} {t:5s} ends={dict(total.most_common(8))} {dead}")
        keep = {k: v for k, v in samp.items()
                if any(x in k for x in ("ODDR", "RAM16", "BSRAM", "ALU", "MUX2"))}
        if keep:
            print(f"      notable: {dict(list(keep.items())[:4])}")


if __name__ == "__main__":
    main()
