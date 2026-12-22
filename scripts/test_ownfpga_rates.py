#!/usr/bin/env python3
"""The sample rates the firmware prints for our own FPGA design are the ones it makes.

Until 2026-12-18 they were not: the design knew six of the 21 timebase codes
and ran the rest at 12.5 kS/s, under labels of up to 125 MS/s. This reads the
dividers out of the RTL and compares every code with scope_timebase.c.
"""
import os
import re
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RTL = (ROOT / "fpga/rtl/cap3_top.v").read_text()
SLOW_HZ, FAST_HZ, CODES = 12.5e6, 125e6, 21


def rtl_rates(rtl):
    fast = re.search(r"fast\s*<= \{sr, si\} < 8'h(\w+) \|\| \{sr, si\} == 8'h(\w+);", rtl)
    fast = {c for c in range(CODES) if c < int(fast[1], 16) or c == int(fast[2], 16)}
    table = {int(c, 16): int(n) + 1 for c, n in re.findall(r"8'h(\w+):\s+dtab = 15'd(\d+);", rtl)}
    default = int(re.search(r"default: dtab = 15'd(\d+);", rtl)[1]) + 1
    m = re.search(r"dl <= c2\[3\] \? 5'd(\d+) : c2\[2:0\] == 3'd6 \? 5'd(\d+) : c2\[2:0\] == 3'd5 \? 5'd(\d+) : 5'd(\d+);", rtl)
    d8, d6, d5, d0 = (int(x) + 1 for x in m.groups())
    div = lambda c: d8 if c & 8 else d6 if c & 7 == 6 else d5 if c & 7 == 5 else d0
    return [FAST_HZ / div(c) if c in fast else SLOW_HZ / table.get(c, default) for c in range(CODES)]


def firmware_rates():
    prog = '#include "scope_timebase.h"\n#include <stdio.h>\nint main(void){for(int c=0;c<%d;c++)' \
           'printf("%%.9g\\n",(double)scope_timebase_sample_rate((unsigned char)c));}\n' % CODES
    ui = ROOT / "firmware/src/ui"
    with tempfile.TemporaryDirectory() as t:
        (Path(t) / "m.c").write_text(prog)
        subprocess.run([os.environ.get("HOST_CC", "cc"), "-std=gnu11", "-DFPGA_HW_EDGE_SELECT=1", f"-I{ui}",
                        f"{t}/m.c", str(ui / "scope_timebase.c"), "-lm", "-o", f"{t}/m"], check=True)
        return [float(x) for x in subprocess.run([f"{t}/m"], check=True, capture_output=True, text=True).stdout.split()]


class OwnFpgaRates(unittest.TestCase):
    def test_every_code(self):
        rtl, fw = rtl_rates(RTL), firmware_rates()
        self.assertEqual(len(fw), CODES)
        for c, (a, b) in enumerate(zip(rtl, fw)):
            self.assertAlmostEqual(a / b, 1.0, places=5, msg=f"code 0x{c:02X}: FPGA {a:g} S/s, firmware says {b:g}")

    def test_notices_a_wrong_divider(self):
        bad = RTL.replace("8'h0C:   dtab = 15'd49;", "8'h0C:   dtab = 15'd999;")
        self.assertNotEqual(bad, RTL)
        self.assertNotAlmostEqual(rtl_rates(bad)[0x0C] / firmware_rates()[0x0C], 1.0, places=3)


if __name__ == "__main__":
    unittest.main()
