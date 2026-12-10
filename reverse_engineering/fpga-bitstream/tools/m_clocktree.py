#!/usr/bin/env python3
"""m_clocktree.py — enumerate the stock scope design's GLOBAL CLOCK SOURCES.

Why this exists (2026-08-13): m_timebase.py (progress log M8) concluded "there
is no capture-rate control in the fabric" from three checks — BSRAM WREA tied
VCC, every address-counter CE tied VCC, and the ADC clock-out ODDR having
constant data pins (= a plain clock forward). All three are true. But all three
live on the DATA/ENABLE side. None of them looks at the CLOCK ITSELF. A clock
that is gated or divided in the fabric changes the effective sample rate without
touching WREA or any CE, so M8's evidence could not have detected it. Same
failure mode as the /2 SPI reads and the floating MISO: a measurement used to
rule out something it was structurally blind to.

This tool closes that blind spot by walking the clock tree from the top:

  pad / PLL / fabric cell  ->  {BL,BR,TL,TR}{B,M}DCLK{n}  ->  SPINEnn
                           ->  GTx0 -> GBOx -> GB{n}0 (tile clock taps)

The chipdb (apycula/GW1N-2.msgpack.xz) supplies the dedicated-clock-input nodes
({row,col,wire} -> BDCLK name); the unpacked netlist supplies everything else.

KNOWN GAP, stated up front: apycula._clock_data has NO 'GW1N-2' entry, so the
final GBOx -> GB{n}0 hop (which is hard wiring, not a pip, and therefore never
appears in the netlist) cannot be resolved from the chipdb for our device. That
means this tool tells you WHAT the clock sources are and WHICH SPINES they
drive, but not yet which GB index each spine lands on. Do not guess it — see
docs/06-progress-log.md M10 for the two ways to settle it.

Usage:  python3 m_clocktree.py [--chipdb PATH] [--verbose]

The chipdb load needs msgspec (or msgpack+cattrs), which is not in the system
python on mars; use a venv. Everything else is stdlib.
"""

import argparse
import os
import re
import sys
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
NET = os.path.join(HERE, "m5", "scope_unpacked.v")
APICULA = os.path.join(HERE, "apicula")
CHIPDB = os.path.join(APICULA, "apycula", "GW1N-2.msgpack.xz")

CONST = {"VCC", "VSS", "GND", "VDD"}
norm = lambda w: w[1:] if w.startswith("`") else w

OUT_PORTS = {"IBUF": {"O"}, "IOBUF": {"O"}, "OBUF": set(), "LUT4": {"F"},
             "MUX2": {"O"}, "ALU": {"SUM", "COUT", "F"},
             "DLE": {"Q"}, "DLCE": {"Q"},
             "IDDRC": {"Q0", "Q1"}, "ODDRC": {"Q0", "Q1"}}


class Netlist:
    def __init__(self, path):
        txt = open(path).read()
        self.alias = {a: norm(b) for a, b in
                      re.findall(r"^`define\s+(\S+)\s+(\S+)", txt, re.M)}
        self.assign = {norm(d): norm(s) for d, s in
                       re.findall(r"^assign\s+(\S+)\s*=\s*(\S+?);", txt, re.M)}
        self.init = {n: int(v, 16) for n, v in
                     re.findall(r"^defparam\s+(\S+)\.INIT\s*=\s*16'h([0-9A-Fa-f]+);",
                                txt, re.M)}
        self.type, self.ports, self.produced_by = {}, {}, {}
        for t, n, b in re.findall(r"^([A-Z][A-Z0-9_]*)\s+(\S+)\s*\((.*?)\);",
                                  txt, re.S | re.M):
            pl = [(k, norm(v)) for k, v in
                  re.findall(r"\.(\w+)\(([^)]*)\)", b) if v.strip()]
            self.type[n] = t
            self.ports[n] = dict(pl)
            outs = ({p for p, _ in pl if p.startswith("DO")} if t == "BSRAM"
                    else OUT_PORTS.get(t, {"O", "F", "Q", "Q0", "Q1", "SUM", "COUT"}))
            for p, v in pl:
                if p in outs and v not in CONST:
                    self.produced_by[v] = n

    def trace(self, net, limit=64):
        """Follow aliases/routing assigns back to the first driving cell.
        Returns (path, endpoint_description)."""
        path, seen = [net], set()
        while net not in seen and len(path) < limit:
            seen.add(net)
            if net in self.alias:
                net = self.alias[net]
            elif net in self.assign:
                net = self.assign[net]
            elif net in self.produced_by:
                c = self.produced_by[net]
                desc = f"{self.type[c]} {c}"
                if self.type[c] == "IBUF":
                    desc += f"  PAD={self.ports[c].get('I')}"
                return path, desc
            else:
                return path, "(no driver — unpacker gap or constant)"
            path.append(net)
        return path, "(loop/limit)"


def lut_eqn(init):
    """Decode a LUT4 INIT into a readable equation over the inputs it depends on."""
    dep = [b for b in range(4)
           if any(((init >> m) & 1) != ((init >> (m ^ (1 << b))) & 1)
                  for m in range(16))]
    if not dep:
        return f"CONST {init & 1}", dep
    terms = []
    for m in range(16):
        if not (init >> m) & 1:
            continue
        if any((m >> b) & 1 for b in range(4) if b not in dep):
            continue          # canonical rep: non-dependent inputs held at 0
        terms.append(" & ".join(("" if (m >> b) & 1 else "~") + f"I{b}"
                                for b in sorted(dep)))
    return " | ".join(f"({t})" for t in terms) or "0", dep


def load_dclk_nodes(path):
    """chipdb: dedicated-clock-input node name -> [(row, col, wire), ...] (1-based)."""
    sys.path.insert(0, APICULA)
    from apycula.chipdb import load_chipdb          # needs msgspec/msgpack
    db = load_chipdb(path)
    out = {}
    for name, (wtype, wires) in db.nodes.items():
        if "DCLK" not in name:
            continue
        out[name] = sorted((r + 1, c + 1, w) for (r, c, w) in wires)
    return out, db


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--chipdb", default=CHIPDB)
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()

    nl = Netlist(NET)

    # ---- 1. dedicated clock inputs: which are actually driven? -------------
    print("=" * 74)
    print("1. DEDICATED CLOCK INPUTS (chipdb nodes) — driven vs tied off")
    print("=" * 74)
    try:
        dclk, _db = load_dclk_nodes(args.chipdb)
    except ImportError as e:
        print(f"  !! chipdb load needs msgspec/msgpack ({e}); skipping section 1")
        dclk = {}
    live = {}
    for name in sorted(dclk):
        for (r, c, w) in dclk[name]:
            vnet = f"R{r}C{c}_{w}"
            src = nl.assign.get(vnet)
            if src is None or src in CONST:
                if args.verbose:
                    print(f"  {name:10s} {vnet:16s} -- tied off / unused")
                continue
            path, desc = nl.trace(vnet)
            live[name] = (vnet, desc)
            print(f"  {name:10s} {vnet:16s} <- {desc}")
    print(f"  => {len(live)} of {sum(len(v) for v in dclk.values())} "
          f"dedicated clock inputs are driven")

    # ---- 2. spines: which source drives which spine ------------------------
    print()
    print("=" * 74)
    print("2. GLOBAL SPINES (assign R*C*_SPINEnn = <source>)")
    print("=" * 74)
    spines = defaultdict(set)
    for dst, src in nl.assign.items():
        m = re.match(r"R\d+C\d+_(SPINE\d+)$", dst)
        if m:
            spines[re.sub(r"^R\d+C\d+_", "", src)].add(m.group(1))
    for src in sorted(spines, key=lambda s: sorted(spines[s])):
        sl = ", ".join(sorted(spines[src], key=lambda x: int(x[5:])))
        print(f"  {src:12s} -> {sl}")
    if not spines:
        print("  (none found)")

    # ---- 3. fabric-generated clocks: decode them ---------------------------
    print()
    print("=" * 74)
    print("3. FABRIC-GENERATED CLOCKS (a clock source that is a LUT/DFF)")
    print("=" * 74)
    print("   These are what M8 could not see: a gated or divided clock changes")
    print("   the capture rate with WREA and every CE still tied to VCC.")
    for name, (vnet, desc) in sorted(live.items()):
        if desc.startswith(("IBUF", "(")):
            continue
        cell = desc.split()[1]
        print(f"\n  {name}  <-  {desc}")
        if nl.type.get(cell) == "LUT4":
            init = nl.init.get(cell)
            if init is not None:
                eq, dep = lut_eqn(init)
                print(f"    INIT=0x{init:04x}   F = {eq}")
            for p in ("I0", "I1", "I2", "I3"):
                net = nl.ports[cell].get(p)
                if not net:
                    continue
                _, d = nl.trace(net)
                tag = "  <-- GLOBAL CLOCK" if "_GB" in _[-1] else ""
                print(f"      {p} {net:14s} -> {_[-1]:18s} {d}{tag}")
        else:                                   # sequential clock source
            for p in ("CLK", "D", "CE", "RESET", "LSR", "CLEAR"):
                net = nl.ports[cell].get(p)
                if not net:
                    continue
                _, d = nl.trace(net)
                tag = "  <-- GLOBAL CLOCK" if "_GB" in _[-1] else ""
                print(f"      {p:5s} {net:14s} -> {_[-1]:18s} {d}{tag}")

    # ---- 4. tap census -----------------------------------------------------
    print()
    print("=" * 74)
    print("4. COLUMN TAPS (GTx0 <- SPINEnn) and the unresolved GBOx -> GB{n}0 hop")
    print("=" * 74)
    taps = defaultdict(list)
    for dst, src in nl.assign.items():
        m = re.match(r"R(\d+)C(\d+)_(GT\d0)$", dst)
        if m:
            taps[m.group(3)].append((int(m.group(1)), int(m.group(2)),
                                     re.sub(r"^R\d+C\d+_", "", src)))
    for gt in sorted(taps):
        by_src = defaultdict(list)
        for r, c, s in taps[gt]:
            by_src[s].append(c)
        for s, cols in sorted(by_src.items()):
            print(f"  {gt}  <- {s:10s}  at columns {sorted(cols)}")
    gbfan = defaultdict(int)
    for m in re.finditer(r"R\d+C\d+_(GB\d0)\b", open(NET).read()):
        gbfan[m.group(1)] += 1
    print("\n  GB tap-net census (nets mentioning each spine index):")
    for g, n in sorted(gbfan.items(), key=lambda kv: -kv[1]):
        print(f"    {g}: {n}")
    print("\n  NOTE: no R*C*_GB{n}0 net has a driver in the netlist — the")
    print("  GBOx -> GB{n}0 hop is hard wiring described by apycula's")
    print("  _clock_data['<device>']['tap_start'], which has NO GW1N-2 entry.")

    # ---- 5. spine -> GB index, resolved by anchoring, not by assumption -----
    print()
    print("=" * 74)
    print("5. SPINE -> GB INDEX (resolved 2026-08-13 by three independent anchors)")
    print("=" * 74)
    print("""  The hard-wired hop cannot be read from the chipdb for GW1N-2, so it was
  pinned by asking which spine each subsystem is actually clocked from and
  checking that against what that subsystem must physically be:

    A. The SPI receiver (R16C9: LUT4_3.I0 IS the SI pad, DFFE_0/1/2 are a
       3-bit bit-counter) is clocked from GB00. A flop that samples SI can
       only be clocked by SCLK  =>  GB00 = SPINE16/24 = BLBDCLK3 = SCLK pad.
    B. All 15 IDDRC (the ADC input registers) and BSRAM_0/BSRAM_3 CLKA are on
       GB20  =>  GB20 = SPINE18/26 = TRPLL0CLK1. The capture clock is a PLL
       output, which is what a sample clock must be.
    C. The ADC clock-forward ODDR (R5C1_ODDRC_B) is on GB50  =>  GB50 =
       SPINE21/29 = TRPLL0CLK2. Clock out to the ADC on one PLL output,
       sample the return on another: textbook source-synchronous.

  A fourth check falls out and is what killed the earlier objection to this
  mapping: BRBDCLK1 is generated by DFFRE R16C17_DFFE_0, which is itself
  clocked by GB00 = SCLK. So GB30 is an SCLK-DERIVED clock -- no combinational
  loop, which the mapping would otherwise have implied.

  | GB   | spine   | source                          | clocks                     |
  |------|---------|---------------------------------|----------------------------|
  | GB00 | 16 / 24 | BLBDCLK3 = SPI SCLK pad         | SPI receiver; the GB30 gen |
  | GB10 | 17 / 25 | TRBDCLK1 = LUT4 R4C13_LUT4_1    | (fabric clock gate)        |
  | GB20 | 18 / 26 | TRPLL0CLK1 (PLL out 1)          | 15x IDDRC, BSRAM_0/3 CLKA  |
  | GB30 | 19 / 27 | BRBDCLK1 = DFFRE R16C17_DFFE_0  | BSRAM_1/2 CLKB (read side) |
  | GB40 | 20 / 28 | TRBDCLK0 = LUT4 R4C13_LUT4_7    | BSRAM_1/2 CLKA (WRITE side)|
  | GB50 | 21 / 29 | TRPLL0CLK2 (PLL out 2)          | ADC clock-forward ODDR     |
  | GB60 | --      | via GT10 <- P47D (undecoded)    | 1 tap                      |
  | GB70 | --      | via GT10 <- P37D/P47D (undec.)  | BSRAM_0/3 CLKB, 85 taps    |

  CONSEQUENCE: the scope capture BSRAMs are written on the raw PLL clock, but
  BSRAM_1/2 are written on a GATED FABRIC CLOCK. That is the rate control M8
  reported as absent -- it is simply not on the buffer M8 was looking at.""")


if __name__ == "__main__":
    main()
