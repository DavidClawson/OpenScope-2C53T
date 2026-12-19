#!/usr/bin/env python3
"""m_segcheck.py — verify the derived GW1N-2 `_segment_data` entry.

Checks two things:

 1. That `create_segments()` now populates `db.segments` for GW1N-2 (loads the
    rebuilt chipdb and counts).
 2. Whether the long-wire (LW) nets that M11/M12 found UNDRIVEN in the unpacked
    scope netlist now acquire a driver once the segment model exists — by diffing
    an OLD netlist (unpacked with the segment-less chipdb) against a NEW netlist
    (unpacked with the patched chipdb).

A net is considered "driven" if it appears as:
  - the LHS of an `assign`, or
  - a `.PORT(net)` connection on an OUTPUT port of a primitive, or
  - a module input port (driven from outside).

Usage:
  python3 m_segcheck.py --chipdb apicula/apycula/GW1N-2.msgpack.xz \
                        --old m5/scope_unpacked.v --new <newly-unpacked>.v
"""
import argparse, os, re, sys, lzma

HERE = os.path.dirname(os.path.abspath(__file__))

# M12 named the undriven LW families explicitly (progress log M11 census +
# M12 Finding 3). These are the nets that block the SPI-receiver / divider sim.
M12_NETS = ["R16C9_LB21", "R16C9_LSR0", "R16C9_LSR1", "R16C9_LSR2"]
# Plus the LWT / SS00 families flagged as undriven at their source.
LW_FAMILIES = ("LB", "LWT", "LWB", "SS", "LWSPINE", "LT02", "LT13")

OUT_PORTS = {"IBUF": {"O"}, "IOBUF": {"O"}, "OBUF": set(), "LUT4": {"F"},
             "MUX2": {"O"}, "ALU": {"SUM", "COUT", "F"},
             "DFF": {"Q"}, "DFFE": {"Q"}, "DFFR": {"Q"}, "DFFRE": {"Q"},
             "DFFS": {"Q"}, "DFFSE": {"Q"}, "DFFC": {"Q"}, "DFFCE": {"Q"},
             "DFFP": {"Q"}, "DFFPE": {"Q"}, "DFFN": {"Q"},
             "DLE": {"Q"}, "DLCE": {"Q"}, "GSR": set(),
             "IDDRC": {"Q0", "Q1"}, "ODDRC": {"Q0", "Q1"}}

norm = lambda w: w[1:] if w.startswith("`") else w


def driven_nets(path):
    """Return the set of net names that have at least one driver."""
    txt = open(path).read()
    driven = set()
    # module input ports (driven externally)
    m = re.search(r"module\s+top\s*\((.*?)\)\s*;", txt, re.S)
    ports = set()
    if m:
        ports = {p.strip() for p in m.group(1).replace("\n", "").split(",")}
    for pm in re.finditer(r"^\s*input\s+(\S+)\s*;", txt, re.M):
        driven.add(norm(pm.group(1)))
    # assign LHS
    for am in re.finditer(r"^\s*assign\s+(\S+)\s*=", txt, re.M):
        driven.add(norm(am.group(1)))
    # `define aliases: `define A B  means A resolves to B. Track aliases so a net
    # driven under either name counts.
    alias = {}
    for dm in re.finditer(r"^`define\s+(\S+)\s+(\S+)", txt, re.M):
        alias[dm.group(1)] = norm(dm.group(2))
    # instance output-port connections
    for im in re.finditer(r"(\w+)\s+\w+\s*\(([^;]*?)\)\s*;", txt, re.S):
        prim = im.group(1)
        if prim not in OUT_PORTS:
            continue
        body = im.group(2)
        for cm in re.finditer(r"\.(\w+)\s*\(\s*([^)]*?)\s*\)", body):
            port, net = cm.group(1), cm.group(2).strip()
            if port in OUT_PORTS.get(prim, set()) and net:
                driven.add(norm(net))
    # resolve aliases: if `A is driven, A is driven too, and vice versa
    for a, b in alias.items():
        if b in driven:
            driven.add(a)
        if a in driven:
            driven.add(b)
    return driven, alias


def used_lw_nets(path):
    """All wire declarations that look like LW nets (candidate sinks)."""
    txt = open(path).read()
    nets = set()
    for wm in re.finditer(r"^\s*wire\s+(R\d+C\d+_\w+)\s*;", txt, re.M):
        n = wm.group(1)
        tail = n.split("_", 1)[1]
        if any(tail.startswith(f) for f in LW_FAMILIES):
            nets.add(n)
    return nets


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--chipdb", default=os.path.join(HERE, "apicula/apycula/GW1N-2.msgpack.xz"))
    ap.add_argument("--old", default=os.path.join(HERE, "m5/scope_unpacked.v"))
    ap.add_argument("--new", required=True)
    args = ap.parse_args()

    print("=" * 70)
    print("CHECK 1 — does create_segments() populate db.segments for GW1N-2?")
    print("=" * 70)
    import msgspec
    from apycula.chipdb import Device
    dev = msgspec.msgpack.decode(lzma.open(args.chipdb).read(), type=Device)
    print(f"chipdb: {args.chipdb}")
    print(f"db.segments count: {len(dev.segments)}")
    if not dev.segments:
        print("  !! EMPTY — entry not applied to this artifact. Rebuild chipdb.")
        sys.exit(1)
    cols = sorted(set(k[1] for k in dev.segments))
    idxs = sorted(set(k[2] for k in dev.segments))
    brows = sorted(set(s["bottom_row"] for s in dev.segments.values()))
    print(f"  cols covered: {cols}")
    print(f"  seg idxs:     {idxs}")
    print(f"  bottom_rows:  {brows} (expected [18] for the 19-row die)")

    print()
    print("=" * 70)
    print("CHECK 2 — do the M12 undriven LW nets acquire a driver?")
    print("=" * 70)
    old_driven, _ = driven_nets(args.old)
    new_driven, _ = driven_nets(args.new)
    print(f"old netlist: {args.old}")
    print(f"new netlist: {args.new}")
    print(f"total driven nets  old={len(old_driven)}  new={len(new_driven)}  "
          f"delta=+{len(new_driven - old_driven)}")

    print("\n-- named M12 nets --")
    for n in M12_NETS:
        print(f"  {n:16s} old={'DRV' if n in old_driven else '---'}  "
              f"new={'DRV' if n in new_driven else '---'}")

    # LW-family driver coverage across the whole netlist
    print("\n-- LW-family driver coverage (all R*C*_ nets, by family) --")
    def fam(n):
        tail = n.split("_", 1)[1]
        for f in LW_FAMILIES:
            if tail.startswith(f):
                return f
        return None
    from collections import Counter
    old_by = Counter(); new_by = Counter()
    lw_all = used_lw_nets(args.old) | used_lw_nets(args.new)
    for n in lw_all:
        f = fam(n)
        if not f:
            continue
        if n in old_driven: old_by[f] += 1
        if n in new_driven: new_by[f] += 1
    print(f"  {'family':10s} {'old driven':>10s} {'new driven':>10s} {'delta':>7s}")
    for f in LW_FAMILIES:
        o, nn = old_by[f], new_by[f]
        print(f"  {f:10s} {o:10d} {nn:10d} {nn-o:+7d}")

    # Newly-driven LW nets (the payoff): driven in new, not in old
    newly = sorted(n for n in lw_all if n in new_driven and n not in old_driven)
    print(f"\n-- LW nets NEWLY driven (new only): {len(newly)} --")
    for n in newly[:40]:
        print(f"    {n}")
    if len(newly) > 40:
        print(f"    ... (+{len(newly)-40} more)")


if __name__ == "__main__":
    main()
