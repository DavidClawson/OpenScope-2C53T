#!/usr/bin/env python3
"""m_divider.py — extract and micro-simulate the fabric divider that gates GB40
(the BSRAM_1/2 write clock, M11), in pure Python.

Why: the GB40 gate cone (1231 cells) contains the SPI receiver, so M11 could
not say WHICH bit sets the rate. iverilog can't help (single forced clock kills
the domains; 18% pins dangle). But the divider itself is a small synchronous
cluster: extract the flop set + next-state logic, evaluate it cycle-accurately
in Python, and measure the gate's period directly. External inputs (anything
outside the cluster) are reported with their sources — a divisor register
would show up there as SPI-receiver flops.

Seeds: the counter flops seen in the GB40 gate cone (m_regime.py):
R7C12_DFFE_4/5, R13C8_DFFE_*, R12C12_DFFE_*, R5C12_DFFE_1, R13C5_DFFE_*.
The cluster is grown to the fixpoint of "flops whose D-cone only uses cluster
flops, constants, dangles, or declared externals".

Outputs of interest each tick:
  * R4C13_LUT4_7.F  (GB40 gate)
  * R4C13_LUT4_1.F  (GB10 gate)
"""
import os, sys
from collections import deque

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from m_timebase import Netlist, lut_eqn, NET, norm, CONST

nl = Netlist(NET)

SEQ = {"DFF", "DFFE", "DFFR", "DFFRE", "DFFS", "DFFSE", "DFFC", "DFFCE",
       "DFFP", "DFFPE", "DFFN", "DFFNE", "DFFNRE", "DFFNCE"}


def drive(net):
    """Resolve net through routing to ('cell', name) / ('const', v) / ('dangle', net)."""
    cur = norm(net)
    for _ in range(60):
        if cur in CONST:
            return ("const", 1 if cur in ("VCC", "VDD") else 0)
        if cur in ("1'b1",):
            return ("const", 1)
        if cur in ("1'b0",):
            return ("const", 0)
        k, d = nl.resolve(cur)
        if k is None:
            return ("dangle", cur)
        if k == "cell":
            return ("cell", d)
        cur = d
    return ("dangle", cur)


class Expr:
    """Evaluable node: LUT tree over flop-Q / const / external leaves."""
    def __init__(self, kind, **kw):
        self.kind = kind
        self.__dict__.update(kw)

    def eval(self, state, ext):
        if self.kind == "const":
            return self.v
        if self.kind == "flop":
            return state[self.name]
        if self.kind == "ext":
            return ext.get(self.name, 0)
        if self.kind == "lut":
            idx = 0
            for i, sub in enumerate(self.ins):
                idx |= (sub.eval(state, ext) & 1) << i
            return (self.init >> idx) & 1


externals = {}          # name -> description
def build_expr(net, flops, depth=0, stack=None):
    stack = stack or set()
    kind, d = drive(net)
    if kind == "const":
        return Expr("const", v=d)
    if kind == "dangle":
        externals.setdefault(d, "DANGLE")
        return Expr("ext", name=d)
    cell = d
    t = nl.type[cell]
    if t in SEQ:
        if cell in flops:
            return Expr("flop", name=cell)
        externals.setdefault(cell, f"flop outside cluster ({t})")
        return Expr("ext", name=cell)
    if t == "LUT4":
        if cell in stack or depth > 24:
            externals.setdefault(cell, "comb loop / too deep")
            return Expr("ext", name=cell)
        init = nl.init.get(cell, 0)
        ins = []
        pmap = dict(nl.inputs.get(cell, []))
        for i, port in enumerate(("I0", "I1", "I2", "I3")):
            src = pmap.get(port)
            if src is None:   # tied — check ports dict for constants
                v = nl.ports[cell].get(port, "VSS")
                ins.append(Expr("const", v=1 if norm(v) in ("VCC", "VDD", "1'b1") else 0))
            else:
                ins.append(build_expr(src, flops, depth + 1, stack | {cell}))
        return Expr("lut", init=init, ins=ins)
    externals.setdefault(cell, f"non-LUT cell ({t})")
    return Expr("ext", name=cell)


def flop_deps(cell):
    """Flop cells appearing in this flop's D cone (quick, for cluster growth)."""
    deps, extern = set(), set()
    pmap = dict(nl.inputs.get(cell, []))
    q = deque()
    if "D" in pmap:
        q.append(pmap["D"])
    seen = set()
    while q:
        net = q.popleft()
        kind, d = drive(net)
        if kind != "cell" or d in seen:
            continue
        seen.add(d)
        t = nl.type[d]
        if t in SEQ:
            deps.add(d)
        elif t == "LUT4":
            for p, s in nl.inputs.get(d, []):
                q.append(s)
        else:
            extern.add(d)
    return deps, extern


# ---- grow cluster from seeds ----
seeds = {"R7C12_DFFE_4", "R7C12_DFFE_5", "R13C8_DFFE_1", "R13C8_DFFE_2",
         "R13C8_DFFE_3", "R12C12_DFFE_1", "R12C12_DFFE_3", "R12C12_DFFE_5",
         "R5C12_DFFE_1", "R13C5_DFFE_0", "R13C5_DFFE_4", "R13C5_DFFE_5",
         "R4C13_DFFE_1", "R4C13_DFFE_2", "R14C8_DFFE_4"}
seeds = {s for s in seeds if s in nl.type}
cluster = set(seeds)
for _ in range(6):
    new = set()
    for f in cluster:
        deps, _ = flop_deps(f)
        new |= deps
    if new <= cluster:
        break
    cluster |= new
print(f"cluster: {len(cluster)} flops")
for f in sorted(cluster):
    print("  ", nl.type[f], f)

# ---- build next-state expressions ----
nextstate, ce_expr, clk_of = {}, {}, {}
for f in sorted(cluster):
    pmap = dict(nl.inputs.get(f, []))
    nextstate[f] = build_expr(pmap["D"], cluster) if "D" in pmap else Expr("const", v=0)
    ce_expr[f] = build_expr(pmap["CE"], cluster) if "CE" in pmap else Expr("const", v=1)
    clk_of[f] = pmap.get("CLK", "?")

gates = {}
for gname, gcell in (("GB40", "R4C13_LUT4_7"), ("GB10", "R4C13_LUT4_1")):
    gates[gname] = build_expr(nl.ports[gcell]["F"] if "F" in nl.ports[gcell]
                              else dict(nl.inputs.get(gcell, [])).get("I0", "VSS"),
                              cluster) if False else None
# gate output = evaluate the gate LUT itself over cluster state:
def gate_expr(gcell):
    init = nl.init.get(gcell, 0)
    pmap = dict(nl.inputs.get(gcell, []))
    ins = []
    for i, port in enumerate(("I0", "I1", "I2", "I3")):
        src = pmap.get(port)
        if src is None:
            v = nl.ports[gcell].get(port, "VSS")
            ins.append(Expr("const", v=1 if norm(v) in ("VCC", "VDD", "1'b1") else 0))
        else:
            ins.append(build_expr(src, cluster))
    return Expr("lut", init=init, ins=ins)

g40 = gate_expr("R4C13_LUT4_7")
g10 = gate_expr("R4C13_LUT4_1")

print(f"\nexternal inputs ({len(externals)}):")
for name, desc in sorted(externals.items()):
    print(f"  {name}: {desc}")

# clock domain census of cluster
print("\nclock nets:")
for f in sorted(cluster):
    print(f"  {f}: CLK={clk_of[f]}")

# ---- simulate ----
def run(ext, ticks=4000, label=""):
    state = {f: 0 for f in cluster}
    hist40, hist10 = [], []
    for t in range(ticks):
        hist40.append(g40.eval(state, ext))
        hist10.append(g10.eval(state, ext))
        newstate = {}
        for f in cluster:
            if ce_expr[f].eval(state, ext):
                newstate[f] = nextstate[f].eval(state, ext)
            else:
                newstate[f] = state[f]
        state = newstate
    def period(h):
        # rising-edge intervals in the last half
        edges = [i for i in range(len(h)//2, len(h)-1) if h[i] == 0 and h[i+1] == 1]
        if len(edges) < 2:
            return f"no periodicity (ones={sum(h)}/{len(h)})"
        iv = {edges[i+1]-edges[i] for i in range(len(edges)-1)}
        return f"period(s)={sorted(iv)} pulses={len(edges)}"
    print(f"\n[{label}] GB40: {period(hist40)}")
    print(f"[{label}] GB10: {period(hist10)}")

run({}, label="all externals=0")
run({n: 1 for n in externals}, label="all externals=1")
