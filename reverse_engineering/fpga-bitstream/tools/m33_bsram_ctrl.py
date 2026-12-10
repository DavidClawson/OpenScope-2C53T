#!/usr/bin/env python3
"""M33: BSRAM control-surface map — closes the "BSRAMSEL 20 dead nets" item.

The M14 census flagged 20 floating BLKSEL* nets ("real gap, relevant to the
M12 divider/read-mux questions"). Findings here:

1. ROOT CAUSE of the 20 nets: they are macro-internal alias nets (M7 class —
   the unpacker never emits the BSRAM-belt-pin <-> aux-tile-wire connection).
   Their physical wires are the CE/LSR muxes of the macro's aux tiles; stock
   programs those muxes with LW-trunk sources (W212/E211/E212/N212/E271 family,
   design-specific: probes leave the tiles empty). The trunks have NO pip
   drivers anywhere (hardwired, UNK153-169 class) and their wire2global root
   wires are undriven -> the nets resolve to VSS rails.

2. NAMING RECONCILIATION (trap for future probes): pip-table source names are
   LW-segment names (W212); the netlist RHS shows the localized root name
   (R10C4_W21) via chipdb.wire2global (inter-tile regex ([NESW])([128]\\d)(\\d),
   segment digit dropped, wrap-around roots). Same match, two namings — do not
   read this as a contradiction.

3. RESULT: ALL 36 BLKSEL pins (9 x 4 BSRAMs) = VSS/0 -> STATIC block select,
   matching vendor bsram-fix.md practice ("connect BLKSEL[2:0] to constants ...
   decoder manipulates the Clock Enable port"). The dynamic behaviour lives in
   the CE/CLK pins instead:
     BSRAM_0/3 (capture buffers):  CLKA = rPLL F5 (PLL-rate GB20 domain),
       CLKB = IBUF R5C1 (25 MHz osc pad directly!), CE/CEA = LUT4-gated,
       CEB = LUT4-gated, OCEB = VSS, WRE/OCE = VCC (write-through).
     BSRAM_1/2: CLKA = LUT4:R4C13_LUT4_7 (fabric-generated clock, shared),
       CLKB = DFFRE:R16C17.Q, CE/CEA = DFFSE:R12C7.Q, CEB = VCC/FLOAT(LB71),
       OCE/OCEB = VCC.
   => classic rate-crossing memory architecture: write at PLL rate, read out
   at system rate (confirms+refines M25 H1: CLKB rides the osc IBUF net
   directly, not merely the GB70 domain).

Usage:
  apicula/.venv/bin/python3 m33_bsram_ctrl.py map     # control-surface map
  apicula/.venv/bin/python3 m33_bsram_ctrl.py pips    # CE/LSR mux census vs probe
"""
import importlib.resources
import json
import os
import re
import sys
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "apicula"))

from apycula.bslib import read_bitstream
import apycula.chipdb as chipdb

WORK = os.path.join(HERE, "..", "work", "stock")
NET = os.path.join(WORK, "scope_unpacked_m22_flat.v")
AMAP = os.path.join(WORK, "bsram_alias_map.json")
FS = os.path.join(WORK, "scope.fs")
PROBE = os.path.join(HERE, "..", "work", "oracle", "probe_M.fs")

CTRL = re.compile(r"^(CLK|OCE|CE|WRE|RESET|BLKSEL)")


def load_net():
    txt = open(NET).read()
    alias = {m.group(1): m.group(2)
             for m in re.finditer(r"^`define (\S+) (\S+)$", txt, re.M)}
    drv = {}
    for m in re.finditer(r"^assign `?(\S+?)`? = `?(\S+?)`?;", txt, re.M):
        s = m.group(2).lstrip("`")
        while s in alias:
            s = alias[s]
        d = m.group(1).lstrip("`")
        while d in alias:
            d = alias[d]
        drv.setdefault(d, set()).add(s.lstrip("`"))
    prim_out = defaultdict(list)
    prim_all = {}
    for m in re.finditer(r"^(\w+) (\S+) \(\n(.*?)\n\);", txt, re.M | re.S):
        t, n, b = m.groups()
        pp = dict(re.findall(r"\.(\w+)\((`?\w+)\)", b))
        prim_all[(t, n)] = pp
        for p in ("Q", "F", "O", "Q0", "Q1"):
            if p in pp:
                w = pp[p].lstrip("`")
                while w in alias:
                    w = alias[w]
                prim_out[w.lstrip("`")].append((t, n, p))
    return txt, alias, drv, prim_out, prim_all


def resolver(alias, drv, prim_out, amap):
    def res(w, s=0):
        while w in alias and s < 80:
            w = alias[w]
            s += 1
        return w.lstrip("`")

    def classify(net, depth=0):
        """Resolve a pin net (amap-aware) to its terminal driver."""
        cur = res(net)
        if cur in amap:
            cur = amap[cur]
        seen = set()
        while depth < 60:
            outs = prim_out.get(cur)
            if outs:
                t, n, p = outs[0]
                return f"{t}:{n}.{p}"
            srcs = drv.get(cur, set())
            if not srcs:
                if cur in ("VSS", "1'b0"):
                    return "VSS/0"
                if cur in ("VCC", "1'b1"):
                    return "VCC/1"
                return f"FLOAT({cur})"
            if len(srcs) > 1:
                return f"MULTI{sorted(srcs)[:3]}"
            nxt = sorted(srcs)[0]
            if nxt == cur or cur in seen:
                return f"LOOP({cur})"
            seen.add(cur)
            cur = res(nxt)
            if cur in amap:
                cur = amap[cur]
            depth += 1
        return f"DEPTH({cur})"

    return res, classify


def cmd_map():
    txt, alias, drv, prim_out, prim_all = load_net()
    amap = json.load(open(AMAP))
    _, classify = resolver(alias, drv, prim_out, amap)
    blk_n_vss = 0
    for bi in range(4):
        pp = prim_all[("BSRAM", f"BSRAM_{bi}")]
        byval = defaultdict(list)
        for pin in sorted(pp):
            if not CTRL.match(pin):
                continue
            v = classify(pp[pin])
            byval[v].append(pin)
            if pin.startswith("BLKSEL") and v == "VSS/0":
                blk_n_vss += 1
        print(f"== BSRAM_{bi}:")
        for v, pins in sorted(byval.items()):
            print(f"   {v:38s} <- {','.join(pins)}")
    print(f"\nBLKSEL pins resolving to VSS/0: {blk_n_vss}/36")


def cmd_pips():
    with importlib.resources.path("apycula", "GW1N-2.msgpack.xz") as path:
        db = chipdb.load_chipdb(path)
    dests = ["CE0", "CE1", "CE2", "LSR2"]
    tiles = [(9, c) for c in range(1, 7)] + [(9, c) for c in range(13, 19)]

    def census(p):
        bitmap, _, _, _ = read_bitstream(p)
        bm = chipdb.tile_bitmap(db, bitmap)
        out = {}
        for (r, c) in tiles:
            t = db[(r, c)]
            tile = bm.get((r, c))
            for dest in dests:
                srcs = t.pips[dest]
                union = set().union(*srcs.values())
                if tile is None:
                    out[(r, c, dest)] = (0, "VCC(empty)")
                    continue
                used = {(rr, cc) for rr, cc in union if tile[rr][cc] == 1}
                matches = [s for s, b in srcs.items() if b == used and used]
                loc = ""
                if len(matches) == 1:
                    loc = chipdb.wire2global(r + 1, c + 1, db, matches[0])
                    out[(r, c, dest)] = (len(used), f"{matches[0]} @{loc}")
                else:
                    out[(r, c, dest)] = (len(used), str(matches) if matches
                                         else "VCC" if not used else "?")
        return out

    stock = census(FS)
    probe = census(PROBE) if os.path.exists(PROBE) else {}
    ndiff = sum(1 for k in stock if stock[k] != probe.get(k))
    print(f"{'tile.dest':16s} {'stock (src @ localized-root)':40s} probe")
    for k in sorted(stock):
        s, pr = stock[k], probe.get(k, ("-"))
        mark = "  <<" if s != pr else ""
        print(f"{str(k):34s} {str(s):40s} {pr}{mark}")
    print(f"\n{ndiff}/{len(stock)} mux-censuses differ stock vs probe")


if __name__ == "__main__":
    what = sys.argv[1] if len(sys.argv) > 1 else "map"
    {"map": cmd_map, "pips": cmd_pips}[what]()
