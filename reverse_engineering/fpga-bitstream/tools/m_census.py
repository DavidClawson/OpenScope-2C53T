#!/usr/bin/env python3
"""m_census.py — precise census of undriven ("dead") nets in an unpacked netlist.

Extends the M11 pin-level census (progress log 2026-08-13) to *net* granularity:
parse scope_unpacked.v, build the driver map (instance outputs + assigns +
alias chains), then list every referenced-but-never-driven net, grouped by
naming family, with consumer counts and examples.

Families seen so far (see docs/06-progress-log.md M11/M12/M13):
  LB#   long-wire (LW) branch wires        — undriven at source (segment gap)
  LWT#  LW tap/branch wires                — ditto
  SS##  span/straight-through wires        — ditto
  F#    intra-CLS fast lanes (slot outputs)— "unpacker's F-lane gap" (M12)
  X##   ALU inter-slice carry/cross wires  — arithmetic-chain gap
  CIN#  ALU carry-in                       — ditto
  UNK#  unnamed hard-wired mux inputs      — M12: LWT sources dangle here
  GB#   global-clock spine taps            — EXPECTED dead; TB force-drives

Usage:
  python3 m_census.py [netlist.v]          # default work/stock/scope_unpacked.v
Writes JSON summary next to the script: m_census.json
"""
import json
import os
import re
import sys
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_NET = os.path.join(HERE, "..", "work", "stock", "scope_unpacked.v")

# output ports per primitive type (ports that DRIVE a net)
OUTPUT_PORTS = {
    "LUT4": {"F"},
    "MUX2": {"O"},
    "ALU": {"SUM", "COUT"},
    "BSRAM": {f"DO{i}" for i in range(36)},
    "RAM16SDP4": {"DO"},
    "IBUF": {"O"},
    "IOBUF": {"O"},
    "OBUF": set(),
}
for _p in ("DFFE", "DFFSE", "DFFRE", "DFFCE", "DFFPE", "DLCE", "DLE"):
    OUTPUT_PORTS[_p] = {"Q", "QN"}
OUTPUT_PORTS["IDDRC"] = {"Q0", "Q1"}
OUTPUT_PORTS["ODDRC"] = {"Q0", "Q1"}


LITERAL_RE = re.compile(r"^[0-9]*'[hbdHBDoOaAxXzZ][0-9a-fA-FxXzZ_]+$|^(1'b[01xXzZ])$")


def is_literal(w):
    return bool(LITERAL_RE.match(w)) or re.match(r"^\d+$", w) is not None


def split_ports(v):
    """Split a port connection value into net tokens, dropping Verilog literals."""
    v = re.sub(r"\d*'[hbdHBDoOaAxXzZ][0-9a-fA-FxXzZ_]+", " ", v)
    return [norm(x) for x in re.findall(r"[`\w]+", v)]


def norm(w):
    return w[1:] if w.startswith("`") else w.strip()


FAMILY_PATTERNS = [
    # clock infrastructure — EXPECTED dead; the TB force-drives GB taps
    (r"_(SPINE\d+|\w*BDCLK\d+|LWSPINE\w*|GT\d+)$", "CLKINFRA (clock tree)"),
    (r"_GB\d+$", "GB  (global clock tap)"),
    (r"_CLK\d+$", "CLK (tile clock)"),
    # LW / segment network — needs segment-fuse decode (M13)
    (r"_LB\d+$", "LB  (LW branch)"),
    (r"_LWT\d+$", "LWT (LW tap)"),
    (r"_SS\d+$", "SS  (span/straight)"),
    (r"_UNK\d+$", "UNK (unnamed mux)"),
    # fabric internals
    (r"_F\d+$", "F   (fast lane)"),
    (r"_X\d+$", "X   (ALU cross)"),
    (r"_CIN\d*$", "CIN (ALU carry-in)"),
    (r"_LSR\d+$", "LSR (local set/reset)"),
    (r"_BSRAMBLKSEL\w*$", "BSRAMSEL (block select)"),
    # inter-tile routing channels
    (r"_[SENW]\d+$", "RT  (routing channel)"),
    # IO / pad-side
    (r"_I[AB]$", "IO  (pad input side)"),
    (r"_O[AB]$", "IO  (pad output side)"),
    (r"_IOB$", "IO  (bidir pad)"),
]


def family(net):
    for pat, name in FAMILY_PATTERNS:
        if re.search(pat, net):
            return name
    return "other"


def main():
    net_path = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_NET
    txt = open(net_path).read()

    # ---- module ports are TB-driven, never "dead" ----
    module_ports = set()
    m = re.search(r"module top\((.*?)\);", txt, re.S)
    if m:
        module_ports = {p.strip() for p in m.group(1).split(",")}
    for kw in ("input", "output", "inout"):
        module_ports |= set(re.findall(rf"^{kw} (\S+);", txt, re.M))

    # ---- all declared/wired nets ----
    declared = set(re.findall(r"^wire (\S+);", txt, re.M))

    # ---- aliases (`define a b) — union-find style collapse ----
    alias_pairs = [(norm(a), norm(b))
                   for a, b in re.findall(r"^`define\s+(\S+)\s+(\S+)", txt, re.M)]

    # ---- assigns ----
    assigns = [(norm(d), norm(s))
               for d, s in re.findall(r"^assign\s+(\S+)\s*=\s*(\S+?);", txt, re.M)]

    # ---- instances: type, name, port->net ----
    inst_re = re.compile(r"^([A-Z][A-Z0-9_]*)\s+(\S+)\s*\((.*?)\);", re.S | re.M)
    drivers = set()          # nets driven by some output port
    consumers = defaultdict(list)   # net -> [(inst, port)]
    for t, n, body in inst_re.findall(txt):
        outs = OUTPUT_PORTS.get(t)
        for p, v in re.findall(r"\.(\w+)\(([^)]*)\)", body):
            # handle bus concatenations {a, b, c}; literals dropped by split_ports
            for net in split_ports(v):
                if net == "":
                    continue
                if outs and p in outs:
                    drivers.add(net)
                elif p == "IO":
                    pass  # pad net: driven only by IOBUF.O
                else:
                    consumers[net].append((t, n, p))

    for d, s in assigns:
        drivers.add(d)
        if not is_literal(s):
            consumers[s].append(("assign", d, "="))

    # collapse aliases: a net is driven if IT or any alias-equivalent is driven
    parent = {}

    def find(x):
        parent.setdefault(x, x)
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    def union(a, b):
        ra, rb = find(a), find(b)
        if ra != rb:
            parent[rb] = ra

    for a, b in alias_pairs:
        union(a, b)
    # assigns also mean dst tracks src (they are the same wire downstream)
    for d, s in assigns:
        # keep direction: dst is driven; do NOT union (fanout semantics differ)
        pass

    driven_roots = {find(d) for d in drivers}

    dead = []
    for net in sorted(consumers):
        if net in module_ports or is_literal(net) or net in ("VCC", "VSS"):
            continue
        if net not in drivers and find(net) not in driven_roots:
            dead.append(net)

    # ---- group ----
    groups = defaultdict(list)
    for net in dead:
        groups[family(net)].append(net)

    total_pins = sum(len(v) for v in consumers.values())
    print(f"netlist: {net_path}")
    print(f"declared wires: {len(declared)}   consumed nets: {len(consumers)}   "
          f"driver nets: {len(drivers)}")
    print(f"consumer pin references: {total_pins}")
    print(f"DEAD nets (referenced, never driven): {len(dead)}")
    print(f"dead-net pin references: {sum(len(consumers[n]) for n in dead)}")
    print()
    print(f"{'family':22s} {'nets':>6s} {'pins':>7s}  example consumers")
    for fam in sorted(groups, key=lambda f: -len(groups[f])):
        nets = groups[fam]
        pins = sum(len(consumers[n]) for n in nets)
        ex = nets[0]
        excons = consumers[ex][:2]
        exs = ", ".join(f"{t}.{n}.{p}" for t, n, p in excons) if excons else "-"
        print(f"{fam:22s} {len(nets):6d} {pins:7d}  {ex} <- [{exs}]")

    # break the "other" bucket down by name suffix token — keeps triage honest
    if "other" in groups:
        suf = defaultdict(lambda: [0, 0])
        for net in groups["other"]:
            tok = net.rsplit("_", 1)[-1] if "_" in net else net
            suf[tok][0] += 1
            suf[tok][1] += len(consumers[net])
        print("\n'other' bucket by suffix token (nets, pins):")
        for tok, (n, p) in sorted(suf.items(), key=lambda kv: -kv[1][1])[:15]:
            print(f"  *{tok:20s} {n:5d} nets {p:6d} pins")

    out = {
        "netlist": net_path,
        "dead_net_count": len(dead),
        "families": {
            fam: {
                "nets": len(nets),
                "pins": sum(len(consumers[n]) for n in nets),
                "examples": nets[:20],
            } for fam, nets in groups.items()
        },
    }
    jpath = os.path.join(HERE, "m_census.json")
    with open(jpath, "w") as f:
        json.dump(out, f, indent=1)
    print(f"\nwrote {jpath}")


if __name__ == "__main__":
    main()
