#!/usr/bin/env python3
"""m_countchk.py — is the R7C12/R13C8/R13C5/R12C12/R5C12 flop group feeding the
GB40 gate a COUNTER (⇒ programmable division ⇒ slow-timebase/23x candidate) or
just independent control state?

Counter signature: each flop's D-cone contains its own Q and/or the lower-order
flops' Qs (ripple/binary toggle), and the group's Qs fan into the gate LUT.
Independent-state signature: D-cones come from outside the group (SPI receiver,
ADC, etc.), no self/among-group feedback.
"""
import os, sys
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from m_timebase import Netlist, lut_eqn, NET, norm, CONST

nl = Netlist(NET)
SEQ = {"DFF", "DFFE", "DFFR", "DFFRE", "DFFS", "DFFSE", "DFFC", "DFFCE",
       "DFFP", "DFFPE", "DFFN", "DFFNE"}

# flops named in the GB40 gate cone (m_regime depth-3 dump)
GROUP = ["R7C12_DFFE_4", "R7C12_DFFE_5", "R13C8_DFFE_1", "R13C8_DFFE_2",
         "R13C8_DFFE_3", "R5C12_DFFE_1", "R12C12_DFFE_1", "R12C12_DFFE_3",
         "R12C12_DFFE_5", "R13C5_DFFE_0", "R13C5_DFFE_4", "R13C5_DFFE_5"]
GROUP = [g for g in GROUP if g in nl.type]


def qnet(cell):
    return nl.ports[cell].get("Q")


group_q = {qnet(g): g for g in GROUP if qnet(g)}


def dcone_reaches(cell, maxdepth=12):
    """flop Qs (any) and pads reached in this flop's D cone."""
    reached_flops, reached_pads, ext = set(), set(), set()
    pmap = dict(nl.inputs.get(cell, []))
    start = pmap.get("D")
    if not start:
        return reached_flops, reached_pads, ext
    seen, stack = set(), [(start, 0)]
    while stack:
        net, d = stack.pop()
        net = norm(net)
        if net in seen or net in CONST or d > maxdepth:
            continue
        seen.add(net)
        if net in group_q:
            reached_flops.add(group_q[net])
            continue
        k, t = nl.resolve(net)
        if k is None:
            continue
        if k == "cell":
            ct = nl.type[t]
            if ct in SEQ:
                reached_flops.add(t)  # a flop outside the group
                continue
            if ct in ("IBUF", "IOBUF"):
                reached_pads.add(nl.ports[t].get("I", t))
                continue
            for _, s in nl.inputs.get(t, []):
                stack.append((s, d + 1))
        else:
            stack.append((t, d + 1))
    return reached_flops, reached_pads, ext


print(f"group: {len(GROUP)} flops\n")
selffeed = 0
for g in GROUP:
    flops, pads, _ = dcone_reaches(g)
    in_group = flops & set(GROUP)
    if g in in_group:
        selffeed += 1
    others = flops - set(GROUP)
    print(f"{g:16s} D<- group:{sorted(x.replace('_DFFE','') for x in in_group)}"
          f"  self:{g in flops}")
    if others:
        print(f"                 ext-flops: {sorted(list(others))[:6]}")
    if pads:
        print(f"                 pads: {sorted(pads)[:6]}")

print(f"\nself-feeding flops: {selffeed}/{len(GROUP)}")
# among-group edges => counter/state-machine coupling
edges = 0
for g in GROUP:
    flops, _, _ = dcone_reaches(g)
    edges += len((flops & set(GROUP)) - {g})
print(f"among-group D edges (excl self): {edges}")
print("=> counter/FSM if self-feed high AND among-group edges present;"
      " independent latches if both ~0")
