#!/usr/bin/env python3
"""Hand probe for the M56 two-flop diagnostic images (guest-diag2, guest-vdiag2).

Releases the SPI3 bus (`fpga busrelease`), drives PB3 (SCLK), PB5 (MOSI), PB6
(CS) as GPIO and reads PB4 (MISO), all over the USB shell. Never run this
through the MCP server: it takes over the FPGA pins.

CS low reads qp (MOSI high presets it to 1, an SCLK rising edge loads 0);
CS high reads qn (MOSI high clears it to 0, an SCLK rising edge loads 1).
Each round expects (MOSI-high, released, after-SCLK) = (1,1,0) for qp and
(0,0,1) for qn. Note: a flop's power-up value equals its preset/clear value on
this family, so preset/clear only show up after a clock edge has worked.
"""
import os, re, sys
sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..', 'tools', 'openscope_host'))
from openscope.device import Device
d = Device.open()
def sh(l): return d.shell(l).strip()
def rd():
    r = sh('gpio read B4'); m = re.search(r'PB4 = ([01])', r)
    if not m: raise SystemExit(f'bad read: {r!r}')
    return int(m.group(1))
def setp(p, v): r = sh(f'gpio set {p} {v}'); assert 'ERR' not in r, r
sh('fpga busrelease')
for p in ('B6', 'B3', 'B5'): sh(f'gpio mode {p} out')
setp('B3', 1); setp('B5', 0)
def pulse_sclk(): setp('B3', 0); setp('B3', 1)
for rnd in range(3):
    for cs, name, want in ((0, 'qp', (1, 1, 0)), (1, 'qn', (0, 0, 1))):
        setp('B6', cs)
        before = rd()
        setp('B5', 1); a = rd()          # async preset / clear asserted
        setp('B5', 0); b = rd()          # released: does it hold?
        pulse_sclk(); c = rd()           # clock edge loads the other value
        got = (a, b, c)
        print(f'round {rnd} {name}: start {before}  MOSI-high {a}  released {b}  after SCLK {c}   '
              f'want {want}  {"OK" if got == want else "MISMATCH"}')
setp('B6', 1)
