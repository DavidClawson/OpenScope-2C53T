#!/usr/bin/env python3
"""M26 helper: find which INS_LOC syntax actually pins a primitive's placement.

Runs gw_sh on a 1-flop design with a candidate constraint line, unpacks the
result, and back-traces the output pad through assigns/primitive ports to the
user flop instance, reporting its tile. Default (no constraint) placement of
this design is known to be the R12C1 neighbourhood.

Usage: python3 m26_loc_syntax.py '<CST line>'
"""
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fuzz

PN = "GW1N-UV1P5QN48XFC7/I6"
V = """
module top(input wire clk, input wire d, output wire q);
  DFF myff (.CLK(clk), .D(d), .Q(q));
endmodule
"""


def drivers_and_ports(txt):
    drv = {}
    for m in re.finditer(r'^assign `?(\S+?)`? = `?(\S+?)`?;', txt, re.M):
        drv.setdefault(m.group(1), set()).add(m.group(2))
    ports_of = {}
    for m in re.finditer(r'^(\w+) (\w+) \(\n(.*?)\n\);', txt, re.M | re.S):
        typ, name, body = m.groups()
        pp = dict(re.findall(r'\.(\w+)\((\w+)\)', body))
        ports_of[(typ, name)] = pp
        for p, net in pp.items():
            if p in ('O', 'Q', 'COUT'):
                drv.setdefault(net, set()).add((typ, name, p))
    return drv, ports_of


def find_user_flop(txt):
    """Back-trace from every OBUF input until a DFF* instance .Q is reached."""
    drv, ports_of = drivers_and_ports(txt)
    alias = {}
    for m in re.finditer(r'^`define (\S+) (\S+)$', txt, re.M):
        alias[m.group(1)] = m.group(2)

    def resolve(w, seen=0):
        while w in alias and seen < 64:
            w = alias[w]
            seen += 1
        return w.lstrip('`')

    found = []
    for (typ, name), pp in ports_of.items():
        if typ != 'OBUF':
            continue
        cur = resolve(pp.get('I', ''))
        for _ in range(30):
            srcs = drv.get(cur, set())
            prim = [s for s in srcs if isinstance(s, tuple)]
            wires = [s for s in srcs if isinstance(s, str)]
            if prim:
                t, n, p = prim[0]
                if t.startswith('DFF'):
                    found.append((n, resolve(pp.get('O', ''))))
                    break
            if not wires:
                break
            cur = resolve(wires[0])
    return found


def main():
    cst = sys.argv[1]
    d = tempfile.mkdtemp(prefix="locsint.")
    with open(d + "/top.v", "w") as f:
        f.write(V)
    with open(d + "/top.cst", "w") as f:
        f.write(cst + "\n")
    with open(d + "/run.tcl", "w") as f:
        f.write("set_option -verilog_std sysv2017\n"
                "add_file -type cst top.cst\n"
                "add_file -type verilog top.v\n"
                f"set_device {PN}\nrun pnr\n")
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
    if os.environ.get("GOWIN_LD_PRELOAD"):
        env["LD_PRELOAD"] = os.environ["GOWIN_LD_PRELOAD"]
    r = subprocess.run([os.environ["GOWINHOME"] + "/IDE/bin/gw_sh", "run.tcl"],
                       cwd=d, env=env, capture_output=True, text=True)
    fs = d + "/impl/pnr/project.fs"
    if not os.path.exists(fs):
        print(f"[{cst}] SYNTH FAILED")
        print(r.stdout[-600:])
        return 1
    uv = d + "/out.v"
    subprocess.run(
        [os.path.join(os.path.dirname(os.path.abspath(__file__)), "apicula",
                      ".venv", "bin", "python"), "-m", "apycula.gowin_unpack",
         "-d", "GW1N-2", fs, "-o", uv],
        capture_output=True, text=True,
        cwd=os.path.join(os.path.dirname(os.path.abspath(__file__)), "apicula"))
    txt = open(uv).read()
    hits = find_user_flop(txt)
    orefs = re.findall(r'^OBUF (\S+) \(', txt, re.M)
    print(f"[{cst}] user flop(s): {hits}   OBUF tiles: {orefs[:2]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())