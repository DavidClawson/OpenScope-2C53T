#!/usr/bin/env python3
"""M34: window-flop D/CE cones + BSRAM_1/2 clock cone + DOB consumer census.

Queued at M33 addendum:
 1. D-cones of the two capture-window flops (DFFPE:R13C4_DFFE_2, PLL domain;
    DFFCE:R8C3_DFFE_4, osc domain) back to the SPI arm registers — exact
    window open/close semantics (ARM_FLOP_QS anchors from m_simpolicy).
 2. R4C13_LUT4_7 (BSRAM_1/2 write clock, F=I1|I3) input cones.
 3. DOB/DOA/DO consumer census on BSRAM_0/3 (OCEB=VSS asymmetry: how read
    data exits the capture buffers).

Anchors marked in cones: ARM! = net in ARM_FLOP_QS (SPI arm-write targets),
RX! = SPI receiver cells (R16C8/R16C9/R17C14), PAD = IBUF/OBUF/ODDR.

Usage: apicula/.venv/bin/python3 m34_window_cones.py [cone|dob|all]
"""
import json
import os
import re
import sys
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
WORK = os.path.join(HERE, "..", "work", "stock")
NET = os.path.join(WORK, "scope_unpacked_m22_flat.v")
AMAP = os.path.join(WORK, "bsram_alias_map.json")

ARM_FLOP_QS = {"R13C8_Q4", "R14C8_Q2", "R15C9_Q0", "R15C9_Q2", "R14C9_Q3"}
RX_TILES = ("R16C8_", "R16C9_", "R17C14_")

txt = open(NET).read()
amap = json.load(open(AMAP))
alias = {m.group(1): m.group(2)
         for m in re.finditer(r"^`define (\S+) (\S+)$", txt, re.M)}


def res(w, s=0):
    while w in alias and s < 80:
        w = alias[w]
        s += 1
    return w.lstrip("`")


drv = {}
for m in re.finditer(r"^assign `?(\S+?)`? = `?(\S+?)`?;", txt, re.M):
    drv.setdefault(res(m.group(1)), set()).add(res(m.group(2)))

init = {m.group(1): int(m.group(2), 16)
        for m in re.finditer(r"^defparam (\S+)\.INIT = 16'h([0-9a-fA-F]{4});",
                             txt, re.M)}

prim_all = {}
prim_out = defaultdict(list)   # resolved net -> [(type, name, pin)]
for m in re.finditer(r"^(\w+) (\S+) \(\n(.*?)\n\);", txt, re.M | re.S):
    t, n, b = m.groups()
    pp = dict(re.findall(r"\.(\w+)\((`?\w+)\)", b))
    prim_all[(t, n)] = pp
    for p in ("Q", "F", "O", "Q0", "Q1"):
        if p in pp:
            prim_out[res(pp[p])].append((t, n, p))

try:
    from m28_fsm import decode_lut
except Exception:
    decode_lut = lambda i: (None, None)


def lut_str(t, n):
    ip = prim_all.get((t, n), {})
    i0 = init.get(n)
    s = f"{t}:{n}"
    if i0 is not None:
        name, _ = decode_lut(i0)
        s += f"[{i0:04x}" + (f"={name}" if name else "") + "]"
    return s


def anchor(net):
    tags = []
    if net in ARM_FLOP_QS:
        tags.append("ARM!")
    if any(net.startswith(p) for p in RX_TILES):
        tags.append("RX!")
    return (" " + ",".join(tags)) if tags else ""


def reach(start_net, max_cells=600):
    """BFS backward reachability through LUTs and register D/CE/SET/RESET.
    Returns (reached_cells, reached_regs, reached_pads, stopped)."""
    from collections import deque
    seen_nets = {res(start_net)}
    q = deque([res(start_net)])
    cells, regs, pads = set(), set(), set()
    stopped = False
    while q and len(cells) < max_cells:
        net = q.popleft()
        if net in amap:
            net = amap[net]
        outs = prim_out.get(net)
        srcs = drv.get(net, set())
        if net in ("VSS", "1'b0", "VCC", "1'b1"):
            continue
        if not outs and not srcs:
            if net not in seen_nets:
                seen_nets.add(net)
            continue
        if outs:
            t, n, p = outs[0]
            if (t, n) in cells:
                continue
            cells.add((t, n))
            if t.startswith(("DFF", "DL", "DLL")):
                regs.add((t, n))
                pp = prim_all[(t, n)]
                # recurse through D and control pins
                for dpin, netv in pp.items():
                    if dpin in ("D", "CE", "SET", "RESET", "PRESET",
                                "CLEAR"):
                        w = res(netv)
                        if w not in seen_nets:
                            seen_nets.add(w)
                            q.append(w)
                continue
            if t.startswith(("IBUF", "OBUFC", "ODDRC", "OBUFF")):
                pads.add((t, n))
                continue
            if t.startswith("LUT"):
                pp = prim_all[(t, n)]
                for pin in ("I0", "I1", "I2", "I3"):
                    if pin in pp:
                        w = res(pp[pin])
                        if w not in seen_nets:
                            seen_nets.add(w)
                            q.append(w)
                continue
            # other cell types: stop (record only)
            continue
        # assigns
        for s in sorted(srcs):
            if s not in seen_nets:
                seen_nets.add(s)
                q.append(s)
    if len(cells) >= max_cells:
        stopped = True
    return cells, regs, pads, stopped


def summarize(label, start_net):
    cells, regs, pads, stopped = reach(start_net)
    print(f"== {label}: {start_net}")
    # ARM anchors are Q nets; match by instance Q pin
    arm_hits = []
    for t, n in sorted(regs):
        qn = res(prim_all[(t, n)].get("Q", ""))
        if qn in ARM_FLOP_QS:
            arm_hits.append(f"{t}:{n}({qn})")
    rx_hits = sorted(f"{t}:{n}" for t, n in regs
                     if any(n.startswith(p) for p in RX_TILES))
    # tile histogram of reached registers
    hist = defaultdict(int)
    for t, n in regs:
        tile = "_".join(n.split("_")[:2])
        hist[tile] += 1
    print(f"   reached: {len(cells)} cells, {len(regs)} registers, "
          f"{len(pads)} pads" + ("  [BUDGET STOPPED]" if stopped else ""))
    if arm_hits:
        print(f"   ARM anchors: {arm_hits}")
    if rx_hits:
        print(f"   SPI-RX anchors: {rx_hits}")
    if pads:
        print(f"   pads: {sorted(pads)}")
    top = sorted(hist.items(), key=lambda x: -x[1])[:8]
    print(f"   register tiles: {top}")
    print()


def cmd_cone():
    pp = prim_all[("DFFPE", "R13C4_DFFE_2")]
    summarize("BSRAM_0/3 CEA window flop D (PLL domain)", pp["D"])
    summarize("  ... its CE", pp["CE"])
    pp2 = prim_all[("DFFCE", "R8C3_DFFE_4")]
    summarize("BSRAM_0/3 CEB window flop D (osc domain)", pp2["D"])
    summarize("  ... its CE", pp2["CE"])
    pp3 = prim_all[("LUT4", "R4C13_LUT4_7")]
    summarize("BSRAM_1/2 clk LUT I1", pp3["I1"])
    summarize("BSRAM_1/2 clk LUT I3", pp3["I3"])


def cmd_dob():
    # consumers of every data-output pin of BSRAM_0/3 (and 1/2 for contrast)
    consumers = defaultdict(set)   # net -> set of "TYPE:NAME.pin"
    for (t, n), pp in prim_all.items():
        if t == "BSRAM":
            continue
        for pin, net in pp.items():
            consumers[res(net)].add(f"{t}:{n}.{pin}")
    for bi in (0, 3, 1, 2):
        pp = prim_all[("BSRAM", f"BSRAM_{bi}")]
        tot = used = 0
        usedlist = []
        for pin in sorted(pp):
            if not pin.startswith(("DO",)):
                continue
            net = res(pp[pin])
            tot += 1
            cs = consumers.get(net, set())
            # exclude the BSRAM's own instance
            cs = {c for c in cs if not c.startswith(f"BSRAM:BSRAM_{bi}.")}
            if cs:
                used += 1
                usedlist.append((pin, sorted(cs)[:3]))
        print(f"BSRAM_{bi}: DO* pins={tot} with-consumers={used}")
        for pin, cs in usedlist[:8]:
            print(f"   {pin:8s} -> {cs}")
        if len(usedlist) > 8:
            print(f"   ... (+{len(usedlist)-8} more)")
    print()


if __name__ == "__main__":
    what = sys.argv[1] if len(sys.argv) > 1 else "all"
    if what in ("cone", "all"):
        cmd_cone()
    if what in ("dob", "all"):
        cmd_dob()
