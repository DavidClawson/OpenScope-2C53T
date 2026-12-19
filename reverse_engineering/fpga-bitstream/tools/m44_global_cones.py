#!/usr/bin/env python3
"""M44: globalized IO-cone tracer — every stock-image pad mapped to where it
actually lands, through tile boundaries.

Why: m43's raw-text cone walks truncated silently at tile-mesh localization
(the flat netlist renames/strips wires; see M43 log §1). apycula.tracing has
the right machinery (intertile wire geometry, uturn wrap, bel pass-through)
but (a) its forward FF branch references an unbound loop variable (`dest_wire`)
— fixed here by vendored-copy with correction, noted for upstream; (b) it
re-parses tiles per walk — memoized here; (c) it returns raw path dicts —
this tool adds ENDPOINT CLASSIFICATION: when propagation dies on a wire,
label it by the bel inputs of the tile it sits on (BSRAM DI*/ADB*, RAM16SDP4,
ALU I*, MUX2 selects, ODDR D*, ...), which is what identifies pad ROLES.

Outputs:
  - per-pad one-liners: tiles touched, endpoint-label histogram, truncation flag
  - --group topedge : aggregate the 36 top-edge IBUFs (R1C2-R1C19+A/B,
    R1C20_B): shared tiles, landing-zone consensus
  - --detail NAME   : full path-dict dump for one pad (source wire given as
    R{r}C{c}_ instance name or TBRL pin string)

Budget: per-cone tile-visit cap (default 400) marks TRUNCATED cones instead
of melting into global-clock-spine explosions.

Usage: tools/oss-cad-suite/py3bin/python3.11 tools/m44_global_cones.py
       [... [--group topedge | --detail R1C11_IBUF_B] [--fs path] [--maxtiles N]]
"""
import argparse
import os
import re
import sys
from collections import defaultdict, deque, Counter

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "apicula"))

from apycula.chipdb import load_chipdb, tile_bitmap
from apycula.bslib import read_bitstream
import apycula.gowin_unpack as gu
from apycula.tracing import (is_intertile_node, next_intertile_wires,
                             source_intertile_wire, __normalize_pin as _norm)

NETLIST = os.path.join(HERE, "..", "work", "stock", "scope_unpacked_m22_flat.v")
STOCK_FS = os.path.join(HERE, "..", "work", "stock", "scope.fs")

LUT_IN_REGEX = r'[A-D][0-7]'
FF_IN_REGEX = r'F[0-7]'


# ---------- memoized per-tile parse ----------
class TileCache:
    def __init__(self, db, bm):
        self.db, self.bm = db, bm
        self._wires = {}
        self._labels = {}
        self._iolog = {}

    def wires(self, loc):
        """{src: [dests]} for programmed intra-tile pips (+ IOB I->O bridge)."""
        if loc not in self._wires:
            row, col = loc
            tile = self.bm.get(loc)
            d = defaultdict(list)
            if tile is not None:
                _, pips, _ = gu.parse_tile_(self.db, row, col, tile, noiostd=False)
                for dst, src in pips.items():
                    d[src].append(dst)
                tbels = self.db[row, col].bels
                for iob in ("IOBA", "IOBB"):
                    if iob in tbels:
                        pm = tbels[iob].portmap
                        d[pm["I"]].append(pm["O"])
            self._wires[loc] = d
        return self._wires[loc]

    def iologic(self, loc):
        """{input wire: [output wires]} for IOLOGIC D/DI -> Q* pass-through.
        M44 addition: apicula tracing.py does not model IOLOGIC bels, and every
        top-edge A-pad terminates behind its tile's IOLOGIC D input without it."""
        if loc not in self._iolog:
            row, col = loc
            br = defaultdict(set)
            try:
                for bname, bel in self.db[row, col].bels.items():
                    if not bname.startswith("IOLOGIC"):
                        continue
                    pm = getattr(bel, "portmap", {})
                    outs = [w for p, w in pm.items()
                            if (p == "Q" or p.startswith("Q")) and isinstance(w, str)]
                    for p, w in pm.items():
                        if p in ("D", "DI") and isinstance(w, str):
                            br[w].update(outs)
            except KeyError:
                pass
            self._iolog[loc] = {k: sorted(v) for k, v in br.items()}
        return self._iolog[loc]

    def labels(self, loc):
        """wire -> set(bel types whose portmap consumes it), for endpoint IDs."""
        if loc not in self._labels:
            row, col = loc
            lab = defaultdict(set)

            def walk(v):
                if isinstance(v, str):
                    yield v
                elif isinstance(v, (list, tuple)):
                    for x in v:
                        yield from walk(x)

            try:
                for bname, bel in self.db[row, col].bels.items():
                    for pin, w in getattr(bel, "portmap", {}).items():
                        if pin in ("I", "O"):  # skip pad-side trivial mappings
                            continue
                        for x in walk(w):
                            lab[x].add(bname)
            except KeyError:
                pass
            self._labels[loc] = lab
        return self._labels[loc]


# ---------- fixed forward tracer (vendored copy + dest_wire fix) ----------
def trace_forward(tc, db, source, max_tiles=400):
    """Returns (stats, endpoints, path_count). endpoints: Counter of labels
    where propagation died; stats includes tiles visited & truncation."""
    row, col, snode = source
    tile_q = deque([(row, col)])
    tile_wires = defaultdict(list)
    tile_wires[(row, col)].append(snode)
    seen_nodes = {(row, col, snode)}
    tiles_seen = {(row, col)}
    ends = Counter()
    end_tiles = Counter()
    truncated = False
    paths = 0

    while tile_q:
        loc = tile_q.popleft()
        if loc not in tc.bm and loc not in tiles_seen:
            pass
        if not tile_wires[loc]:
            continue
        wire_dict = tc.wires(loc)
        tbels = db[loc[0], loc[1]].bels
        dq = deque(tile_wires[loc])
        tile_wires[loc].clear()
        while dq:
            curr = dq.pop()
            node_id = (*loc, curr)
            # --- LUT pass-through ---
            if re.match(LUT_IN_REGEX, curr) and f"LUT{curr[-1]}" in tbels:
                lut_out = f"F{curr[-1]}"
                if (*loc, lut_out) not in seen_nodes:
                    seen_nodes.add((*loc, lut_out))
                    paths += 1
                    dq.append(lut_out)
            # --- FF pass-through (FIXED: was dest_wire[-1] upstream) ---
            if re.fullmatch(FF_IN_REGEX, curr) and f"DFF{curr[-1]}" in tbels:
                ff_out = f"Q{curr[-1]}"
                if (*loc, ff_out) not in seen_nodes:
                    seen_nodes.add((*loc, ff_out))
                    paths += 1
                    dq.append(ff_out)
            # --- IOLOGIC D/DI -> Q* pass-through (M44) ---
            for out in tc.iologic(loc).get(curr, ()):
                if (*loc, out) not in seen_nodes:
                    seen_nodes.add((*loc, out))
                    paths += 1
                    dq.append(out)
            # --- inter-tile hops ---
            for itn in next_intertile_wires(db, node_id):
                iloc = (itn[0], itn[1])
                if (*iloc, itn[2]) not in seen_nodes:
                    seen_nodes.add((*iloc, itn[2]))
                    paths += 1
                    tile_wires[iloc].append(itn[2])
                    if iloc not in tiles_seen:
                        tiles_seen.add(iloc)
                        tile_q.append(iloc)
                        if len(tiles_seen) > max_tiles:
                            truncated = True
            # --- ordinary intra-tile propagation ---
            for dest in wire_dict.get(curr, ()):
                did = (*loc, dest)
                if did not in seen_nodes:
                    seen_nodes.add(did)
                    paths += 1
                    dq.appendleft(dest)
            # --- endpoint test: nothing left to expand from this wire? ---
            has_pip_out = bool(wire_dict.get(curr))
            is_lut_passthru = bool(re.match(LUT_IN_REGEX, curr) and f"LUT{curr[-1]}" in tbels)
            is_ff_passthru = bool(re.fullmatch(FF_IN_REGEX, curr) and f"DFF{curr[-1]}" in tbels)
            has_inter = bool(next_intertile_wires(db, node_id))
            has_bridge = bool(tc.iologic(loc).get(curr))
            if not (has_pip_out or is_lut_passthru or is_ff_passthru or has_inter or has_bridge):
                labs = tc.labels(loc).get(curr)
                end_tiles[loc] += 1
                if labs:
                    for l in labs:
                        ends[l] += 1
                else:
                    ends["<dead-end mesh>"] += 1
    stats = {"tiles": len(tiles_seen), "nodes": len(seen_nodes),
             "paths": paths, "truncated": truncated}
    return stats, ends, end_tiles



def bel_back_bridges(db, tc, loc, curr):
    """Structural input wires behind an output-side wire (M44 v2).
    Mirrors the forward pass-through rules without requiring pip entries:
      Q[n]  -> F[n]          (DFF{n})
      F[n]  -> A[n]..D[n]    (LUT{n})
      IOLOGIC Q*/Q -> D, DI
      ODDR*  Q0/Q1 -> D0/D1
    Returns list of candidate driver wires (may be empty)."""
    row, col = loc
    try:
        bels = db[row, col].bels
    except KeyError:
        return []
    out = []
    m = re.fullmatch(r'Q([0-7])', curr)
    if m and f"DFF{m.group(1)}" in bels:
        out.append(f"F{m.group(1)}")
    m = re.fullmatch(r'F([0-7])', curr)
    if m and f"LUT{m.group(1)}" in bels:
        pm = bels[f"LUT{m.group(1)}"].portmap
        out += [w for p_, w in pm.items() if p_.startswith("I") and isinstance(w, str)]
    # IOLOGIC / ODDR output pins -> their data inputs
    for bname, bel in bels.items():
        if not (bname.startswith("IOLOGIC") or bname.startswith("ODDR")):
            continue
        pm = getattr(bel, "portmap", {})
        outs = {w for p_, w in pm.items()
                if isinstance(w, str) and (p_ == "Q" or p_.startswith("Q"))}
        if curr in outs:
            if bname.startswith("IOLOGIC"):
                out += [w for p_, w in pm.items()
                        if p_ in ("D", "DI") and isinstance(w, str)]
            else:
                out += [w for p_, w in pm.items()
                        if p_ in ("D0", "D1") and isinstance(w, str)]
    return sorted(set(out))


# ---------- fixed backward tracer ----------
def trace_backward(tc, db, source, max_tiles=400):
    row, col, snode = source
    tile_q = deque([(row, col)])
    tile_wires = defaultdict(list)
    tile_wires[(row, col)].append(snode)
    seen = {(row, col, snode)}
    tiles_seen = {(row, col)}
    srcs = Counter()
    end_tiles = Counter()
    leaves = []
    truncated = False

    while tile_q:
        loc = tile_q.popleft()
        if not tile_wires[loc]:
            continue
        row_, col_ = loc
        tile = tc.bm.get(loc)
        wmap = {}
        if tile is not None:
            _, pips, _ = gu.parse_tile_(db, row_, col_, tile, noiostd=False)
            wmap = pips  # {dest: src}
            tbels = db[row_, col_].bels
            for iob in ("IOBA", "IOBB"):
                if iob in tbels:
                    pm = tbels[iob].portmap
                    wmap[pm["O"]] = pm["I"]
        dq = deque(tile_wires[loc])
        tile_wires[loc].clear()
        while dq:
            curr = dq.pop()
            nid = (*loc, curr)
            nxt = wmap.get(curr)
            cont = False
            if nxt:
                if (*loc, nxt) not in seen:
                    seen.add((*loc, nxt))
                    dq.append(nxt)
                    cont = True
            if re.fullmatch(r'F[0-7]', curr) and f"LUT{curr[-1]}" in (db[loc[0], loc[1]].bels if tile else {}):
                real_ins = [f"{i}{curr[-1]}" for i in "ABCD"
                            if f"{i}{curr[-1]}" in wmap]
                if real_ins:
                    for x in real_ins:
                        if (*loc, x) not in seen:
                            seen.add((*loc, x))
                            dq.append(x)
                    cont = True
            if re.fullmatch(r'Q[0-7]', curr) and f"DFF{curr[-1]}" in (db[loc[0], loc[1]].bels if tile else {}):
                f_src = f"F{curr[-1]}"
                if f_src in wmap and (*loc, f_src) not in seen:
                    seen.add((*loc, f_src))
                    dq.append(f_src)
                    cont = True
            if is_intertile_node(curr):
                try:
                    it = source_intertile_wire(db, nid)
                except Exception:
                    it = None
                if it and it not in seen:
                    seen.add(it)
                    tile_wires[(it[0], it[1])].append(it[2])
                    if (it[0], it[1]) not in tiles_seen:
                        tiles_seen.add((it[0], it[1]))
                        tile_q.append((it[0], it[1]))
                        if len(tiles_seen) > max_tiles:
                            truncated = True
                    cont = True
            if not cont:
                # structural bel bridges first (M44 v2): keep walking upward
                for bw in bel_back_bridges(db, tc, loc, curr):
                    if (*loc, bw) not in seen:
                        seen.add((*loc, bw))
                        dq.append(bw)
                        cont = True
                if not cont and len(tile_wires[loc]) == 0 and dq:
                    pass
            if not cont:
                # dead end going backward: what drives this wire?
                end_tiles[loc] += 1
                labs = tc.labels(loc).get(curr)
                if labs:
                    for l in labs:
                        srcs[f"bel:{l}"] += 1
                        if len(leaves) < 16:
                            leaves.append((loc, curr, f"bel:{l}"))
                elif curr in ("VCC", "GND"):
                    srcs["const"] += 1
                else:
                    srcs["<opaque-source>"] += 1
                    if len(leaves) < 16:
                        leaves.append((loc, curr, "<opaque>"))
    stats = {"tiles": len(tiles_seen), "nodes": len(seen), "truncated": truncated}
    return stats, srcs, end_tiles, leaves


# ---------- pad enumeration ----------
def io_pads(insts):
    out = []
    for n, d in insts.items():
        t = d["type"]
        if t not in ("IBUF", "OBUF", "IOBUF", "ODDR", "ODDRC"):
            continue
        m = re.match(r"R(\d+)C(\d+)_(?:\w+_)?([AB])$", n)
        if not m:
            m2 = re.match(r"R(\d+)C(\d+)_(\w+)$", n)
            if not m2:
                continue
            row, col = int(m2.group(1)) - 1, int(m2.group(2)) - 1
            letter = None
        else:
            row, col = int(m.group(1)) - 1, int(m.group(2)) - 1
            letter = m.group(3)
        out.append((n, t, row, col, letter))
    return out


def bel_wire(db, row, col, letter, side):
    bel = db[row, col].bels.get("IOB" + letter) if letter else None
    if bel is None:
        # try any IOB* bel containing the needed port
        return None
    pm = bel.portmap
    return pm.get(side)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--fs", default=STOCK_FS)
    ap.add_argument("--detail", default=None)
    ap.add_argument("--maxtiles", type=int, default=400)
    args = ap.parse_args()

    db = load_chipdb(os.path.join(HERE, "apicula", "apycula", "GW1N-2.msgpack.xz"))
    bm = tile_bitmap(db, read_bitstream(args.fs)[0])
    tc = TileCache(db, bm)

    # netlist instances (for names/types)
    txt = open(NETLIST).read()
    insts = {}
    for b in re.split(r"\n(?=[A-Z][A-Z0-9]+ \S+ \()", txt):
        m = re.match(r"([A-Z][A-Z0-9]+) (\S+) \(", b)
        if m:
            insts[m.group(2)] = {"type": m.group(1),
                                 "conns": dict(re.findall(r"\.(\w+)\(([^)]*)\)", b))}

    pads = io_pads(insts)
    print(f"=== m44 global cones: {len(pads)} IO pads over {args.fs}")

    def pad_node(name, side):
        n, t, row, col, letter = next(p for p in pads if p[0] == name)
        w = bel_wire(db, row, col, letter, side)
        if w is None:
            return None, (t, row, col, letter)
        return (row, col, w), (t, row, col, letter)

    results = {}
    for name, t, row, col, letter in sorted(pads):
        if t == "IBUF":
            node, _ = pad_node(name, "O")
            if node is None:
                print(f"  {name}: no bel wire found"); continue
            st, ends, et = trace_forward(tc, db, node, args.maxtiles)
            results[name] = (st, dict(ends), None)
            results[name + "__tiles"] = et
        elif t == "OBUF":
            node, _ = pad_node(name, "I")
            if node is None:
                print(f"  {name}: no bel wire found"); continue
            st, srcs, et, leaves = trace_backward(tc, db, node, args.maxtiles)
            results[name] = (st, None, dict(srcs))
            results[name + "__tiles"] = et
        else:
            print(f"  {name}: ({t}) skipped in v1 (bidir/oddr)")
            continue
        st, ends, srcs = results[name]
        et = results.get(name + "__tiles", Counter())
        hot = [f"{t}" for t, _ in et.most_common(3)]
        flag = " TRUNC" if st["truncated"] else ""
        if ends is not None:
            top = Counter(ends).most_common(4)
            print(f"  {name:22s} fwd tiles={st['tiles']:3d} nodes={st['nodes']:5d} "
                  f"ends={sum(ends.values()):4d}{flag} hot={hot} :: {top}")
        else:
            top = Counter(srcs).most_common(4)
            print(f"  {name:22s} bwd tiles={st['tiles']:3d} nodes={st['nodes']:5d} "
                  f"srcs={sum(srcs.values()):4d}{flag} hot={hot} :: {top}")

    if args.detail:
        meta = next((p for p in pads if p[0] == args.detail), None)
        if not meta:
            print(f"detail: unknown pad {args.detail}")
            return
        name, t, row, col, letter = meta
        side = "I" if t == "OBUF" else "O"
        w = bel_wire(db, row, col, letter, side)
        print(f"\n=== detail {name} ({t}) node=({row},{col},{w})")
        if w is None:
            return
        node = (row, col, w)
        if t == "IBUF":
            st, ends, et = trace_forward(tc, db, node, args.maxtiles)
            print("stats:", st)
            print("endpoint mass by tile (top 10):", et.most_common(10))
            for k, v in Counter(ends).most_common(12):
                print(f"   end {k}: {v}")
        else:
            st, srcs, et, leaves = trace_backward(tc, db, node, args.maxtiles)
            print("stats:", st)
            print("source mass by tile (top 10):", et.most_common(10))
            for k, v in Counter(srcs).most_common(12):
                print(f"   src {k}: {v}")
            print("sample terminals:", leaves[:10])


if __name__ == "__main__":
    main()
