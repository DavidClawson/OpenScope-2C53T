#!/usr/bin/env python3
"""m_timebase.py — is the stock capture RATE programmable, and if so, from where?

Motivation (osc repo, docs/bench_plan_2026-08-14.md "Step 0 — PROVE THE
MECHANISM"): our firmware sends FPGA commands 0x0F/0x10/0x11 with guessed
prescaler/period values and we do not actually know that they change the
effective sample rate. Three candidate mechanisms:

  (A) programmable ADC sample clock  — a fabric divider feeding the ADC clock pin
  (B) programmable decimation        — write-enable or write-address advance
                                       gated by a counter compared to an
                                       SPI-loaded divisor register
  (C) no fabric rate control at all  — capture always runs at the full PLL rate
                                       and the timebase is an MCU-side concern
                                       (read pacing / roll mode / re-arm rate)

This walks the stock netlist and decides between them structurally, with no
bench time. It reports, for each sample BSRAM:

  * the ADC clock-out driver (ODDR data pins: constants => plain clock forward)
  * the write clock / CEA / WREA cones, with LUT INIT decoded to a truth eqn
  * the write-address bit drivers and, for each address-counter register, its
    clock-enable cone
  * whether ANY register in those cones is reachable from the SPI shift-in path
    (the only way a runtime-programmable divisor could be loaded)

Usage:  python3 m_timebase.py [--bram BSRAM_0] [--verbose]

Netlist caveats that apply here (see docs/06-progress-log.md 2026-08-13):
  * BSRAM macro-internal pips are never emitted by gowin_unpack, so several
    ADA*/DIA* nets dangle. m5/bsram_alias_map.json (extracted from the chipdb
    Himbaechel nodes) restores them; this tool applies it.
  * The rPLL is not unpacked, so global clock nets (R*C*_GB*) dangle at their
    spine tap. That is expected and is why clock *rates* cannot be read here —
    only clock *topology*.
"""

import argparse
import json
import os
import re
from collections import defaultdict, deque

HERE = os.path.dirname(os.path.abspath(__file__))
NET = os.path.join(HERE, "m5", "scope_unpacked.v")
ALIAS_MAP = os.path.join(HERE, "m5", "bsram_alias_map.json")

CONST = {"VCC", "VSS", "GND", "VDD"}
norm = lambda w: w[1:] if w.startswith("`") else w

# SPI interface pads (m_simarm.PINS) — the shift-in path a divisor must come from
SPI_SI = "R19C18_IB"
SPI_SCLK = "R19C5_IA"
SPI_CSN = "R19C18_IA"

OUT_PORTS = {
    "IBUF": {"O"}, "IOBUF": {"O"}, "OBUF": set(),
    "LUT4": {"F"}, "MUX2": {"O"}, "ALU": {"SUM", "COUT", "F"},
    "DLE": {"Q"}, "DLCE": {"Q"},
    "IDDRC": {"Q0", "Q1"}, "ODDRC": {"Q0", "Q1"},
}
SEQ_PREFIX = ("DFF", "DL")


class Netlist:
    def __init__(self, path):
        txt = open(path).read()
        self.txt = txt
        self.alias = {a: norm(b) for a, b in
                      re.findall(r"^`define\s+(\S+)\s+(\S+)", txt, re.M)}
        self.assign = {norm(d): norm(s) for d, s in
                       re.findall(r"^assign\s+(\S+)\s*=\s*(\S+?);", txt, re.M)}
        self.init = {n: int(v, 16) for n, v in
                     re.findall(r"^defparam\s+(\S+)\.INIT\s*=\s*16'h([0-9A-Fa-f]+);",
                                txt, re.M)}
        self.type = {}
        self.inputs = defaultdict(list)     # cell -> [(port, net)]
        self.produced_by = {}               # net -> cell
        self.ports = {}                     # cell -> {port: net}
        self.ibuf_out = {}                  # net -> ibuf cell
        self.ibuf_pad = {}                  # ibuf cell -> pad (its .I net)
        for t, n, b in re.findall(r"^([A-Z][A-Z0-9_]*)\s+(\S+)\s*\((.*?)\);",
                                  txt, re.S | re.M):
            pl = [(k, norm(v)) for k, v in
                  re.findall(r"\.(\w+)\(([^)]*)\)", b) if v.strip()]
            self.type[n] = t
            self.ports[n] = dict(pl)
            if t == "BSRAM":
                outs = {p for p, _ in pl if p.startswith("DO")}
            else:
                outs = OUT_PORTS.get(t, {"O", "F", "Q", "Q0", "Q1", "SUM", "COUT"})
            for p, v in pl:
                if v in CONST:
                    continue
                if p in outs:
                    self.produced_by[v] = n
                else:
                    self.inputs[n].append((p, v))
            if t == "IBUF":
                for p, v in pl:
                    if p == "O" and v not in CONST:
                        self.ibuf_out[v] = n
                    elif p == "I":
                        self.ibuf_pad[n] = v
        # BSRAM macro-internal pips the unpacker omits
        self.bsram_alias = {}
        if os.path.exists(ALIAS_MAP):
            self.bsram_alias = json.load(open(ALIAS_MAP))

    def resolve(self, net):
        """One step back. Returns (kind, detail): alias|assign|bsrampip|cell|None."""
        net = norm(net)
        if net in self.alias:
            return "alias", self.alias[net]
        if net in self.assign:
            return "assign", self.assign[net]
        if net in self.produced_by:
            return "cell", self.produced_by[net]
        if net in self.bsram_alias:
            return "bsrampip", self.bsram_alias[net]
        return None, None

    def first_cell(self, net, depth=40):
        """Walk back through routing until a cell / constant / dead end."""
        cur = norm(net)
        for _ in range(depth):
            if cur in CONST:
                return "CONST", cur
            k, d = self.resolve(cur)
            if k is None:
                return "DANGLE", cur
            if k == "cell":
                return self.type[d], d
            cur = d
        return "DEEP", cur

    def cone(self, start_nets, follow_clk=False, max_nodes=300000):
        """Backward BFS. Returns (cells, nets, ibufs). Stops at IBUFs."""
        seen, cells, ibufs = set(), set(), {}
        q = deque(norm(n) for n in start_nets if n and norm(n) not in CONST)
        while q and len(seen) < max_nodes:
            net = q.popleft()
            if net in seen or net in CONST:
                continue
            seen.add(net)
            if net in self.ibuf_out:
                ibufs[net] = self.ibuf_out[net]
                continue
            k, d = self.resolve(net)
            if k in ("alias", "assign", "bsrampip"):
                q.append(d)
            elif k == "cell":
                cells.add(d)
                for port, innet in self.inputs.get(d, ()):
                    if not follow_clk and port == "CLK":
                        continue
                    q.append(innet)
        return cells, seen, ibufs


def lut_eqn(init):
    """Decode a LUT4 INIT into a readable equation over I0..I3, minimised by
    dropping inputs the function does not depend on."""
    if init is None:
        return "?"
    dep = []
    for b in range(4):
        for m in range(16):
            if (m >> b) & 1:
                continue
            if ((init >> m) & 1) != ((init >> (m | (1 << b))) & 1):
                dep.append(b)
                break
    if not dep:
        return "1" if init & 1 else "0"
    terms = []
    for m in range(16):
        if not (init >> m) & 1:
            continue
        # enumerate over dependent inputs only; duplicates collapse
        key = tuple((m >> b) & 1 for b in dep)
        term = " & ".join(f"{'' if v else '~'}I{b}" for b, v in zip(dep, key))
        if term not in terms:
            terms.append(term)
    # collapse: if every minterm over dep appears, it's constant 1
    if len(terms) == 2 ** len(dep):
        return "1"
    return " | ".join(terms)


def describe_gate(nl, net, label, indent="  "):
    t, d = nl.first_cell(net)
    extra = ""
    if t == "LUT4":
        init = nl.init.get(d)
        extra = f"  INIT={init:#06x} => F = {lut_eqn(init)}" if init is not None else ""
    print(f"{indent}{label:10s} {net:30s} <- {t:7s} {d}{extra}")
    return t, d


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--bram", default="BSRAM_0")
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()

    nl = Netlist(NET)
    print(f"netlist: {NET}")
    print(f"cells={len(nl.type)} aliases={len(nl.alias)} assigns={len(nl.assign)} "
          f"bsram-pips={len(nl.bsram_alias)}\n")

    # ---------- (A) ADC clock output ----------
    print("=" * 72)
    print("(A) ADC clock output — ODDR data pins")
    print("=" * 72)
    oddrs = [n for n, t in nl.type.items() if t in ("ODDRC", "ODDR")]
    if not oddrs:
        print("  no ODDR in design")
    for o in oddrs:
        p = nl.ports[o]
        d0, d1 = p.get("D0"), p.get("D1")
        t0, s0 = nl.first_cell(d0) if d0 else ("-", "-")
        t1, s1 = nl.first_cell(d1) if d1 else ("-", "-")
        clk = p.get("CLK")
        print(f"  {o}  CLK={clk}")
        print(f"     D0={d0} <- {t0} {s0}")
        print(f"     D1={d1} <- {t1} {s1}")
        if t0 == "CONST" and t1 == "CONST":
            print(f"     => data pins are CONSTANT: plain clock forwarding of "
                  f"{clk}.\n        No fabric divider. ADC rate is fixed by the "
                  f"PLL config in the bitstream.")
        else:
            print("     => data pins are DRIVEN BY FABRIC: a generated waveform "
                  "(possible divider) — trace it.")
    print()

    # ---------- (B) write-side rate control ----------
    print("=" * 72)
    print(f"(B) {args.bram} write-side control")
    print("=" * 72)
    p = nl.ports[args.bram]
    for port in ("CLKA", "CEA", "OCEA", "WREA", "RESETA"):
        if p.get(port):
            describe_gate(nl, p[port], port)
    print()

    print(f"  write-address bits:")
    addr_regs = {}
    for i in range(14):
        net = p.get(f"ADA{i}")
        if not net:
            continue
        t, d = nl.first_cell(net)
        note = ""
        if t.startswith(SEQ_PREFIX):
            addr_regs[f"ADA{i}"] = d
        elif t == "CONST":
            note = "  (tied — address bit not used / fixed)"
        elif t == "DANGLE":
            note = "  (unresolved even with the alias map)"
        print(f"    ADA{i:<2} {net:30s} <- {t:7s} {d}{note}")

    print(f"\n  address-counter registers: {len(addr_regs)}")
    print("  their clock-enable cones (a decimator would appear here):")
    ce_nets = []
    for bit, cell in sorted(addr_regs.items()):
        ports_ = dict(nl.inputs.get(cell, []))
        ce = ports_.get("CE")
        if ce:
            ce_nets.append(ce)
        t, d = nl.first_cell(ce) if ce else ("-", "-")
        extra = ""
        if t == "LUT4" and nl.init.get(d) is not None:
            extra = f"  INIT={nl.init[d]:#06x} => {lut_eqn(nl.init[d])}"
        print(f"    {bit:<6} {cell:<20} CE={ce} <- {t} {d}{extra}")

    # ---------- (C) verdict ----------
    # NOTE: "does SPI reach this cone" is NOT the discriminator — SPI reaches it
    # via the arm/run control, which is expected and says nothing about rate.
    # The discriminator is whether any rate-bearing gate is a CONSTANT: if the
    # write-enable and every address-counter clock-enable are tied, then a write
    # happens on EVERY capture clock and no divisor can exist, wherever loaded.
    print()
    print("=" * 72)
    print("(C) verdict for this BSRAM")
    print("=" * 72)
    wrea_const = nl.first_cell(p["WREA"])[0] == "CONST" if p.get("WREA") else False
    ce_const = [nl.first_cell(n)[0] == "CONST" for n in ce_nets]
    ctrl_nets = [p[x] for x in ("CEA", "WREA") if p.get(x)] + ce_nets
    cells, nets, ibufs = nl.cone(ctrl_nets)
    pads = {nl.ibuf_pad.get(c, n): c for n, c in ibufs.items()}
    named = {SPI_SI: "SPI serial data in", SPI_SCLK: "SPI clock",
             SPI_CSN: "SPI chip select"}
    seq = sorted(c for c in cells if nl.type[c].startswith(SEQ_PREFIX))
    print(f"  control cone: {len(cells)} cells, {len(seq)} registers, "
          f"{len(pads)} primary inputs")
    for padnet, c in sorted(pads.items()):
        tag = f"  <== {named[padnet]}" if padnet in named else ""
        print(f"    {padnet:20s} ({c}){tag}")
    print()
    print(f"  WREA constant:                {wrea_const}")
    print(f"  address-counter CEs constant: {sum(ce_const)}/{len(ce_const)}")
    if wrea_const and ce_const and all(ce_const):
        print("\n  ==> NO RATE CONTROL in this write path. A sample is written on"
              "\n      every capture clock and the address advances every clock;"
              "\n      there is no counter/divisor to program, from SPI or anywhere."
              "\n      Capture rate == the clock on this BSRAM's global spine,"
              "\n      which is set by the (un-unpacked) PLL config in the bitstream.")
    else:
        print("\n  ==> a non-constant gate exists in the write path — a decimator"
              "\n      is possible here; trace the non-constant net(s) above.")
    if args.verbose:
        print("\n  registers in cone:")
        for c in seq:
            print(f"    {nl.type[c]:8s} {c}")

    # ---------- (D) the PLL blind spot ----------
    print()
    print("=" * 72)
    print("(D) PLL: can the rate be changed by dynamic reconfiguration?")
    print("=" * 72)
    pll = re.findall(r"^assign\s+(\S+)\s*=\s*`?(\S*PLL\S*);", nl.txt, re.M)
    into = re.findall(r"^assign\s+(\S*PLL\S*)\s*=\s*`?(\S+);", nl.txt, re.M)
    print(f"  PLL nets driving fabric (outputs): {len(pll)}")
    for d, s in pll:
        print(f"    {s} -> {d}")
    print(f"  fabric nets driving PLL (inputs):  {len(into)}")
    for d, s in into:
        print(f"    {s} -> {d}")
    outs = sorted({s.split("TRPLL0")[-1] for _, s in pll if "TRPLL0" in s})
    if outs:
        print(f"  distinct PLL clock outputs in use: {len(outs)} ({', '.join(outs)})")
    if not into:
        print("\n  ==> nothing routes INTO the PLL, so no fabric-driven divider"
              "\n      select (dynamic reconfiguration) is visible."
              "\n      CAVEAT: the rPLL is not decoded by the GW1N-2 chipdb, so"
              "\n      absence of PLL *input* routing is weaker evidence than the"
              "\n      absence of a fabric divider above. Closing this properly"
              "\n      needs the PLL fuzzing oracle (Gowin EDA is installed).")


if __name__ == "__main__":
    main()
