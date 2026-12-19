#!/usr/bin/env python3
"""M31: LW trunk selection is SOURCE-LOCATION-DEPENDENT -> UNK167 = CSN trunk.

M29 left the LB21 source as "UNK167 <- entry TBD". Stock CLK2 programming shows
four fabric-sourced entry candidates; only R19C20 (bottom-right corner) carries
CSN (R19C18_IBUF_A = pin 23 / IOB18A / SSPI_CS_N).

Finding (this session): the UNK trunk the router selects for BUFS[n] tracks the
SOURCE's physical pin, so the trunk encodes source location:
  - left  (clk=pin 9,  IOL12)  -> LWT2 <- UNK164   (M27 campaign)
  - right (clk=27, d=29, IOR)  -> LWT2 <- UNK157
  - bottom(clk=20, d=21, IOB9) -> LWT2 <- UNK157
  - stock                      -> LWT2 <- UNK167  (distinct 3rd trunk)
UNK167 is NOT reachable from any general left/right/bottom-middle pin. The only
region left is the bottom-right corner (IOB18) -- but CSN/SI/SCLK/SO there are
DEDICATED SSPI pins (oracle PR2017: "cannot be placed ... dedicated pin (SSPI)"),
so they can't be used as a general-IO probe source. Conclusion: UNK167 is the
bottom-right / CSN trunk. (Direct entry-cell proof is blocked by the dedicated
pins; hypothesis is strong but not bit-proven.)

NOTE: the original plan to clock the probe from CSN's real pin (23) FAILED --
dedicated SSPI. This script now takes clk/d pin numbers as args for location
sweeps. Usage: python3 m31_csn_lw.py <BUFS_n> <clk_pin> <d_pin>
"""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fuzz

PN = "GW1N-UV1P5QN48XFC7/I6"
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "work", "oracle")

# CSN=pin23 (IOB18A, SSPI_CS_N), SI=pin24 (IOB18B) are DEDICATED SSPI and cannot
# be used as general-IO probe sources. Default below = right-edge IOR17/IOR15.
V = """
module top(input wire clk, input wire d, output wire q0, output wire q1);
  wire n1;
  DFF a (.CLK(clk), .D(d), .Q(n1));
  DFF b (.CLK(n1), .D(d), .Q(q0));
  DFF c (.CLK(n1), .D(d), .Q(q1));
endmodule
"""


def analyze(txt):
    lwt = re.findall(r"^assign \S+_(LWT\d|LWB\d) = (\S+);", txt, re.M)
    clks = []
    for m in re.finditer(r"^assign (R\d+C\d+)_(CLK\d) = `?(\S+?)`?;", txt, re.M):
        tile, clk, src = m.groups()
        if src in ("VCC", "VSS"):
            continue
        if re.match(r"R\d+C\d+_LB\d1$", src):
            continue
        # keep only fabric (X/E/W) sourced pips = entry candidates
        if re.match(r"R\d+C\d+_[XEW]\d+$", src):
            clks.append((tile, clk, src))
    return lwt, clks


def run(n, clk_pin, d_pin):
    cst = (f'IO_LOC "clk" {clk_pin};\nIO_LOC "d" {d_pin};\n'
           f'CLOCK_LOC "n1" BUFS[{n}] = CLK;\n')
    try:
        fs, d = fuzz.synth(V, cst, PN)
    except RuntimeError as e:
        print(f"BUFS[{n}] clk={clk_pin} d={d_pin}: SYNTH FAILED")
        print(str(e)[-800:])
        return None
    os.makedirs(OUT, exist_ok=True)
    keep = os.path.join(OUT, f"probe_LOC{clk_pin}_{d_pin}_BUFS{n}.fs")
    with open(fs, "rb") as fi, open(keep, "wb") as fo:
        fo.write(fi.read())
    uv = os.path.join(OUT, f"probe_LOC{clk_pin}_{d_pin}_BUFS{n}_unpacked.v")
    r = subprocess.run(
        [os.path.join(HERE, "apicula", ".venv", "bin", "python"), "-m",
         "apycula.gowin_unpack", "-d", "GW1N-2", keep, "-o", uv],
        capture_output=True, text=True, cwd=os.path.join(HERE, "apicula"))
    if not os.path.exists(uv):
        print(f"BUFS[{n}]: unpack failed:", r.stdout[-300:], r.stderr[-300:])
        return None
    txt = open(uv).read()
    lwt, clks = analyze(txt)
    print(f"BUFS[{n}] clk={clk_pin} d={d_pin}: LWT/LWB mux selections: {lwt}")
    for tile, clk, src in clks:
        print(f"    entry-cand: {tile}_{clk} <- {src}")
    return uv


if __name__ == "__main__":
    # args: <BUFS_n> <clk_pin> <d_pin>
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 2
    clk_pin = int(sys.argv[2]) if len(sys.argv) > 2 else 27
    d_pin = int(sys.argv[3]) if len(sys.argv) > 3 else 29
    run(n, clk_pin, d_pin)