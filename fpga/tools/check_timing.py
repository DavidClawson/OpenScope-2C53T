#!/usr/bin/env python3
"""Refuse a routed design that is too slow, or whose fast data pins are scattered.

  check_timing.py PNR.json REPORT.json

nextpnr only warns when a path is too slow, and has no timing for the pads.
So: each clock against what it really runs at (clocks.sdc has the targets; this
holds the result to them), every path through logic timed at all, and each
converter pin's first fast register within 2 tiles of its pad (placed freely they were 3 to 19 away,
which spreads one sample's bits over several ns).
"""
import json
import re
import sys

NEED = {'CLKOUTD': ('fast capture', 150.0), 'sclk': ('SPI', 66.0), 'osc': ('slow capture', 27.5)}   # MHz: 10% spare, 20% on the fast one


def main():
    mods = json.load(open(sys.argv[1]))['modules']
    m = max(mods.values(), key=lambda m: len(m['cells']))
    cells, nets = m['cells'], m['netnames']
    fmax = {k: v['achieved'] for k, v in json.load(open(sys.argv[2]))['fmax'].items()}
    names = lambda bit: {n for n, v in nets.items() if bit in v['bits']}
    def xy(c):
        return tuple(map(int, re.match(r'X(\d+)Y(\d+)', c['attributes']['NEXTPNR_BEL']).groups()))

    pads, clk = {}, {}
    for c in cells.values():
        if c['type'] == 'rPLL':
            clk['CLKOUTD'] = names(c['connections']['CLKOUTD'][0])
        if c['type'] == 'IBUF':
            out, pad = c['connections']['O'][0], names(c['connections']['I'][0])
            pads[out] = (c, sorted(pad)[0])
            for k in ('sclk', 'osc'):
                if k in pad:
                    clk[k] = names(out)
    bad = 0
    for k, (what, need) in NEED.items():
        got = [f for n, f in fmax.items() if n in clk.get(k, ())]
        ok = len(got) == 1 and got[0] >= need
        bad += not ok
        print(f"{what} clock: {got[0] if got else 0:.0f} MHz, needs {need:.0f}{'' if ok else '  <-- FAIL'}")

    # Until 2026-12-18 nextpnr had no timing for LUT1 to LUT3 and silently left out
    # every path through one: half the design, a counter that failed among them.
    timed = {(e['cell'], e['port']) for n in json.load(open(sys.argv[2]))['detailed_net_timings'] for e in n['endpoints']}
    drv = {c['connections'][p][0]: c for c in cells.values() for p, d in c['port_directions'].items()
           if d == 'output' and c['connections'].get(p)}

    def from_register(bit, seen):       # through logic, back to a register or a memory?
        c = drv.get(bit)
        if c is None or bit in seen:
            return False
        seen.add(bit)
        if not c['type'].startswith(('LUT', 'MUX2')):
            return c['type'].startswith(('DFF', 'SDP', 'SP', 'DP'))
        return any(from_register(v[0], seen) for p, v in c['connections'].items()
                   if v and c['port_directions'][p] == 'input')

    ends = [(n, p) for n, c in cells.items() if c['type'].startswith('DFF') for p in ('D', 'CE', 'SET', 'RESET')
            if c['connections'].get(p) and from_register(c['connections'][p][0], set())]
    lost = [e for e in ends if e not in timed]
    ok = len(ends) > 1000 and not lost
    bad += not ok
    print(f"register inputs fed by registers: {len(ends)}, without timing {len(lost)} {lost[:4] if lost else ''}{'' if ok else '  <-- FAIL'}")

    lut = {c['connections']['F'][0]: c for c in cells.values() if c['type'].startswith('LUT') and c['connections'].get('F')}
    dist = []
    for n, c in cells.items():
        if not re.match(r'u_fast\.u_[ab]\d\..*u_[pn]$', n) or not c['type'].startswith('DFF'):
            continue
        d = c['connections']['D'][0]
        ins = [d] + [v[0] for k, v in lut.get(d, {'connections': {}})['connections'].items() if k != 'F' and v]
        p = next((pads[b][0] for b in ins if b in pads), None)
        a, z = (xy(p), xy(c)) if p else ((99, 99), (0, 0))
        dist.append(abs(a[0] - z[0]) + abs(a[1] - z[1]))
    ok = len(dist) == 32 and max(dist) <= 2
    bad += not ok
    print(f"converter pins: {len(dist)} of 32 registers found, at most {max(dist, default=99)} tiles from their pad{'' if ok else '  <-- FAIL'}")
    sys.exit(bad != 0)


if __name__ == "__main__":
    main()
