#!/usr/bin/env python3
"""M47/S2: generate the synthesis-smoke-test harness for rtl/ modules:
a scalar-port Verilog top wrapper + a matching IO constraint (.cst) using
ONLY legally-bonded QFN48XF positions.

Why scalars everywhere: the flattened netlist gives every bus bit its own
top-level identity; declaring scalar wrapper ports avoids any bracket-name
ambiguity between yosys JSON, nextpnr cst parsing, and the checker.

Package table (same authority as m45_pad_census):
chipdb db.pinout['GW1N-1P5C']['QFN48XF']  (pin -> (site, [functions])).

SELECTION RULES (plumbing harness only — NOT board-faithful):
  - skip non-IO sites (never touch PLLO/LPLL_* feedback pins or power);
  - skip tiles whose base name is absent from BOTH A and B positions of
    chipdb.pin_bank — the same check gowin_pack performs via loc2bank
    (M47: IOR1A/IOR1B are in the package table but fail it; note stock's
    M34 cone instantiates an IBUF at IOR1B — logged as an open curiosity);
  - otherwise ascending bonded pin order, one port-bit each.

Usage: tools/oss-cad-suite/py3bin/python3.11 tools/m47_synth_harness.py \
    --ports sclk,si,lw,clr,state_stock_order[13:0],y_pulse,z_gate,phase[1:0],shift[5:0],cap,tap \
    --inputs sclk,si,lw,clr --dut spi_receiver \
    --wrapper work/s2_synth/spi_top.v --cst work/s2_synth/spi_top.cst
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "apicula"))
from apycula.chipdb import load_chipdb, rc2tbrl_0, loc2bank  # noqa: E402

CHIPDB = os.path.join(HERE, "apicula", "apycula", "GW1N-2.msgpack.xz")


def parse_ports(specs):
    """'a,b[3:0]' -> [(busname, hi|None, lo|None)] in declared order."""
    out = []
    for s in specs:
        if "[" in s:
            name, rng = s.split("[")
            hi, lo = rng.rstrip("]").split(":")
            out.append((name.strip(), int(hi), int(lo)))
        else:
            out.append((s.strip(), None, None))
    return out


def flatten_bits(ports):
    """-> [(cst_name, busname_or_None, bit_index_or_None)] MSB-first per bus."""
    out = []
    for name, hi, lo in ports:
        if hi is None:
            out.append((name, None, None))
        else:
            for i in range(hi, lo - 1, -1):
                out.append((f"{name}_b{i}", name, i))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ports", required=True)
    ap.add_argument("--inputs", default="", help="comma list of input port names")
    ap.add_argument("--dut", required=True, help="DUT module name to instantiate")
    ap.add_argument("--top", default="spi_top")
    ap.add_argument("--wrapper", required=True)
    ap.add_argument("--cst", required=True)
    ap.add_argument("--simpreload", default="1",
                    help="1: pass .SIM_PRELOAD(0) to the DUT (spi_receiver "
                         "style); 0: no parameter override")
    a = ap.parse_args()

    ports = parse_ports([p.strip() for p in a.ports.split(",")])
    ins = {s.strip() for s in a.inputs.split(",") if s.strip()}

    db = load_chipdb(CHIPDB)
    pkg = db.pinout["GW1N-1P5C"]["QFN48XF"]

    # Tiles the packer will accept: loc2bank succeeds (pin_bank has A or B).
    bank_ok_bases = set()
    for r in range(db.rows):
        for c in range(db.cols):
            try:
                loc2bank(db, r, c)
                bank_ok_bases.add(rc2tbrl_0(db, r, c))
            except (KeyError, TypeError):
                pass

    cands = []
    for pin in sorted(pkg, key=lambda p: int(p)):   # numeric, not lexicographic
        site, _funcs = pkg[pin]
        st = str(site)
        if not st.startswith("IO"):     # skips PLLO/LPLL/power specials
            continue
        if st[:-1] not in bank_ok_bases:
            print(f"note: skipping {st} (pin {pin}): in package table but "
                  f"fails loc2bank — packer would reject")
            continue
        cands.append((int(pin), site))

    bits = flatten_bits(ports)
    assert len(bits) <= len(cands), \
        f"need {len(bits)} pins, package has {len(cands)} usable IO positions"

    # ---------------- Verilog wrapper (all-scalar ports) --------------------
    L = []
    decls_in, decls_out, conns, assigns = [], [], [], []
    for name, hi, lo in ports:
        d = "input" if name in ins else "output"
        vec = "" if hi is None else f"[{hi}:0] " if lo == 0 else f"[{hi}:{lo}] "
        if hi is not None:                      # bus: wrap as internal wire
            wname = f"{name}_w"
            L.append(f"    wire {vec}{wname};")
            conns.append(f"        .{name}({wname})")
            for i in range(hi, lo - 1, -1):
                b = f"{name}_b{i}"
                (decls_out if d == "output" else decls_in).append(b)
                assigns.append(f"    assign {b} = {wname}[{i}];")
        else:
            (decls_in if d == "input" else decls_out).append(name)
            conns.append(f"        .{name}({name})")

    port_lines = ([f"    input  wire {n}" for n in decls_in] +
                  [f"    output wire {n}" for n in decls_out])
    txt = (f"// generated by tools/m47_synth_harness.py — plumbing harness;\n"
           f"// all-scalar ports (flattened-netlist identities); SIM_PRELOAD(0)\n"
           f"// drops every initial block so the synthesis path is GSR-only.\n"
           f"module {a.top}(\n" + ",\n".join(port_lines) + "\n);\n")
    if L:
        txt += "\n".join(L) + "\n"
    pfx = "#(.SIM_PRELOAD(0)) " if a.simpreload == "1" else ""
    txt += (f"\n    {a.dut} {pfx}u_dut (\n"
            + ",\n".join(f"        {c.strip()}" for c in conns)
            + "\n    );\n")
    if assigns:
        txt += "\n".join(assigns) + "\n"
    txt += "endmodule\n"
    os.makedirs(os.path.dirname(os.path.abspath(a.wrapper)), exist_ok=True)
    open(a.wrapper, "w").write(txt)

    # ---------------- CST ----------------------------------------------------
    os.makedirs(os.path.dirname(os.path.abspath(a.cst)), exist_ok=True)
    with open(a.cst, "w") as f:
        f.write("# generated by tools/m47_synth_harness.py — plumbing test,\n"
                "# NOT board-faithful. Ascending bonded QFN48XF IO positions.\n")
        for (cname, _bn, _bi), (pin, _site) in zip(bits, cands):
            f.write(f'IO_LOC "{cname}" {pin};\n')

    print(f"harness: {len(bits)} scalar ports | pins "
          f"{cands[0][0]}..{cands[len(bits)-1][0]} of {len(cands)} usable")
    print(f"wrote {a.wrapper}\nwrote {a.cst}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
