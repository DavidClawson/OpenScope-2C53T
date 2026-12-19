#!/usr/bin/env python3
"""m_readmux.py — locate the shared readout mux (M9: all four BSRAMs' DO nets
reach SPI SO + DRDY) and extract its SELECT signals.

Question (osc 23x regime, trigger_regime_findings addendum 2): opcode 04/05
reads appear to be served from BSRAM_1/2 (slow accumulate record) on our rig
and from BSRAM_0/3 (fast raw path) on stock. If the mux select is a
register-bit flop, its identity tells us what to write on the bench.

Method:
  1. forward dataflow BFS from each BSRAM's DO nets toward R19C5_IOBUF_B (SO),
     recording the path cells (depth-limited, skipping clk/ce ports)
  2. cells reached from BOTH a fast block (0/3) and a slow block (1/2) are the
     merge layer; report the earliest merges (min depth)
  3. for each merge LUT, classify inputs: which side feeds fast data, slow
     data, and which inputs are neither = candidate SELECTS
  4. backtrace each select 3 levels with INIT equations
"""
import os, sys
from collections import deque, defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from m_timebase import Netlist, lut_eqn, NET, norm, CONST
from m_regime import build_fanout, trace, CLKISH_PORTS

nl = Netlist(NET)
fo = build_fanout(nl)

# forward edges: net -> [(cell, in_port)]
consumers = defaultdict(list)
for cell, pins in nl.inputs.items():
    for port, net in pins:
        consumers[net].append((cell, port))
fwd_assign = defaultdict(list)   # src -> [dst]
for d, s in nl.assign.items():
    fwd_assign[s].append(d)
# alias map (defines) forward
fwd_alias = defaultdict(list)
for a, b in nl.alias.items():
    fwd_alias[b].append(a)
# bsram pips forward
fwd_pip = defaultdict(list)
for a, b in nl.bsram_alias.items():
    fwd_pip[b].append(a)


def do_nets(bname):
    return [net for port, net in nl.ports[bname].items()
            if port.startswith("DO") and net not in CONST]


def fwd_reach(start_nets, max_depth=14):
    """BFS forward. Returns {cell: min_depth} for cells whose *data* inputs are
    reached."""
    depth = {}
    seen = set()
    q = deque((norm(n), 0) for n in start_nets)
    while q:
        net, d = q.popleft()
        if net in seen or d > max_depth:
            continue
        seen.add(net)
        for nxt in fwd_assign.get(net, []) + fwd_alias.get(net, []) + fwd_pip.get(net, []):
            q.append((norm(nxt), d))
        for cell, port in consumers.get(net, []):
            if port in CLKISH_PORTS:
                continue
            if cell not in depth or d < depth[cell]:
                depth[cell] = d
                # propagate through the cell's outputs
                t = nl.type[cell]
                for p, v in nl.ports[cell].items():
                    if v in CONST:
                        continue
                    if nl.produced_by.get(v) == cell:
                        q.append((norm(v), d + 1))
    return depth


blocks = [n for n, t in nl.type.items() if t == "BSRAM"]
print("BSRAM blocks:", sorted(blocks))
reach = {b: fwd_reach(do_nets(b)) for b in sorted(blocks)}

fast = set(reach.get("BSRAM_0", {})) | set(reach.get("BSRAM_3", {}))
slow = set(reach.get("BSRAM_1", {})) | set(reach.get("BSRAM_2", {}))
merge = fast & slow
so_cell = "R19C5_IOBUF_B"
print(f"\ncells reached from fast path: {len(fast)}, slow path: {len(slow)}, "
      f"both: {len(merge)}")
print(f"SO ({so_cell}) reached from fast: {so_cell in fast}, slow: {so_cell in slow}")

# earliest merge cells by combined depth
scored = []
for c in merge:
    df = min(reach[b][c] for b in ("BSRAM_0", "BSRAM_3") if c in reach.get(b, {}))
    ds = min(reach[b][c] for b in ("BSRAM_1", "BSRAM_2") if c in reach.get(b, {}))
    scored.append((df + ds, df, ds, c))
scored.sort()
print("\nearliest merge cells (fast_depth, slow_depth):")
for tot, df, ds, c in scored[:12]:
    t = nl.type[c]
    extra = f"  INIT={nl.init[c]:#06x} => {lut_eqn(nl.init[c])}" \
        if t == "LUT4" and c in nl.init else ""
    print(f"  d=({df},{ds}) {t} {c}{extra}")

# for the top merge LUTs: classify inputs and backtrace the non-data ones
fast_nets, slow_nets = set(), set()
def net_reach(start_nets, max_depth=14):
    seen = set()
    q = deque((norm(n), 0) for n in start_nets)
    while q:
        net, d = q.popleft()
        if net in seen or d > max_depth:
            continue
        seen.add(net)
        for nxt in fwd_assign.get(net, []) + fwd_alias.get(net, []) + fwd_pip.get(net, []):
            q.append((norm(nxt), d))
        for cell, port in consumers.get(net, []):
            if port in CLKISH_PORTS:
                continue
            for p, v in nl.ports[cell].items():
                if v in CONST:
                    continue
                if nl.produced_by.get(v) == cell:
                    q.append((norm(v), d + 1))
    return seen

fast_nets = net_reach(do_nets("BSRAM_0") + do_nets("BSRAM_3"))
slow_nets = net_reach(do_nets("BSRAM_1") + do_nets("BSRAM_2"))

print("\n--- input classification + select backtrace for earliest merges ---")
for tot, df, ds, c in scored[:6]:
    if nl.type[c] != "LUT4":
        continue
    extra = f"  INIT={nl.init[c]:#06x} => {lut_eqn(nl.init[c])}" if c in nl.init else ""
    print(f"\n{nl.type[c]} {c}{extra}")
    seen = set()
    for port, src in nl.inputs.get(c, []):
        s = norm(src)
        inf = "FAST" if s in fast_nets else ""
        ins = "SLOW" if s in slow_nets else ""
        cls = (inf + "+" + ins).strip("+") or "OTHER(select?)"
        print(f"  {port} <- {s}  [{cls}]")
        if cls == "OTHER(select?)":
            trace(nl, fo, s, 3, seen, "      ", port)
