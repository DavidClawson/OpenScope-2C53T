#!/usr/bin/env python3
"""m_expand.py — flatten gowin_unpack `define alias macros into bare tokens.

The M20-M22 netlists (scope_unpacked_m2x.v) express electrical-net merges as
Verilog object-like macros (`` `define W ROOT `` + backticked references).
iverilog understands them, but the Python analysis tools (m_cone/m_census/
m_simpolicy policy generation) regex the raw text and see neither the merges
nor consistent names. This tool rewrites a netlist so every macro reference
is replaced by its fully-resolved root wire name:

  * parse `define NAME BODY pairs (BODY is a single bare token in practice),
  * replace every `NAME token with resolve(NAME) (recursive, cycle-guarded),
  * drop the now-redundant `define lines,
  * self-check: every macro-file merge edge (X->Y) must appear in the flat
    file as (resolve(X)->resolve(Y)) among its assign/structure edges --
    reported, not fatal.

Usage: python3 m_expand.py <netlist.v> [-o out.v]   (default: <stem>_flat.v)
"""
import argparse
import os
import re
import sys


def parse_defines(text):
    defs = {}
    for m in re.finditer(r"^`define\s+(\S+)\s+(\S+)\s*$", text, re.M):
        defs[m.group(1)] = m.group(2)
    return defs


def make_resolver(defs):
    cache = {}

    def resolve(name, depth=0):
        if name not in defs:
            return name
        if name in cache:
            return cache[name]
        if depth > 64:
            raise RuntimeError(f"alias chain too deep at {name}")
        r = resolve(defs[name], depth + 1)
        cache[name] = r
        return r

    return resolve


def expand(text, defs):
    resolve = make_resolver(defs)
    # drop the define lines FIRST (a generic `token replacement would eat
    # their leading backtick and leave orphan 'define ...' syntax errors)
    out = re.sub(r"^`define\s+\S+\s+\S+\s*$\n?", "", text, flags=re.M)
    # replace `NAME tokens (backtick + identifier) everywhere
    out = re.sub(r"`(\w+)", lambda m: resolve(m.group(1)), out)
    return out


def selfcheck(macro_text, flat_text, defs):
    """Every macro merge edge should survive as a flat edge."""
    resolve = make_resolver(defs)
    edges = set()
    for m in re.finditer(r"^assign\s+`?(\S+?)`?\s*=\s*`?(\S+?)`?\s*;",
                         macro_text, re.M):
        edges.add((resolve(m.group(1)), resolve(m.group(2))))
    flat_edges = set()
    for m in re.finditer(r"^assign\s+(\S+)\s*=\s*(\S+)\s*;", flat_text, re.M):
        flat_edges.add((m.group(1), m.group(2)))
    missing = {e for e in edges if e not in flat_edges}
    return edges, flat_edges, missing


NET_RE = re.compile(r"\bR\d+C\d+_\w+\b")


def declare_missing(text):
    """Emit `wire` declarations for every referenced-but-undeclared net.

    Latent unpacker/codegen gap (present since the M21 node layer): Himbaechel
    node roots may be UNDECLARED instances (e.g. a row-0 GT10 whose tile never
    references it locally); assigns then carry dangling identifiers that rely
    on implicit-net leniency -- which iverilog rejects at elaboration
    ('Unable to elaborate r-value'). Making them explicit wires preserves the
    intended semantics and compiles clean.
    """
    declared = set()
    # module header ports
    m = re.match(r"^module\s+\w+\s*\(([^)]*)\)", text)
    if m:
        declared.update(p.strip() for p in m.group(1).split(",") if p.strip())
    declared.update(re.findall(r"^(?:input|output|inout)\s+(\S+)\s*;", text, re.M))
    declared.update(re.findall(r"^wire\s+(\S+)\s*;", text, re.M))
    # primitive INSTANCE names share the R*C*_ convention -- never wires
    declared.update(re.findall(r"^[A-Z][A-Z0-9]*\s+(R\d+C\d+_\w+)\s*\(", text, re.M))
    referenced = set(NET_RE.findall(text))
    missing = sorted(referenced - declared)
    if not missing:
        return text, 0
    decl_block = "".join(f"wire {w};\n" for w in missing)
    # insert after the last existing wire declaration (or after ports)
    anchors = list(re.finditer(r"^wire \S+;\s*$", text, re.M))
    if anchors:
        pos = anchors[-1].end()
    else:
        m2 = re.search(r"^(?:input|output|inout)[^\n]*\n", text, re.M)
        # last port-ish declaration line
        last = None
        for m2 in re.finditer(r"^(?:input|output|inout)\s+\S+\s*;\s*$", text, re.M):
            last = m2
        pos = last.end() if last else (m.end() if m else 0)
    out = text[:pos] + "\n" + decl_block + text[pos:]
    return out, len(missing)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("netlist")
    ap.add_argument("-o", "--out", default=None)
    args = ap.parse_args()
    text = open(args.netlist).read()
    defs = parse_defines(text)
    flat = expand(text, defs)
    flat, n_declared = declare_missing(flat)
    out = args.out or (os.path.splitext(args.netlist)[0] + "_flat.v")
    with open(out, "w") as f:
        f.write(flat)
    n_backtick_left = len(re.findall(r"`(?!define|timescale|include)\w+", flat))
    print(f"{args.netlist}: {len(defs)} defines -> {out}")
    print(f"  residual macro tokens in output: {n_backtick_left}")
    print(f"  inserted {n_declared} wire declarations for dangling refs")
    if defs:
        edges, flat_edges, missing = selfcheck(text, flat, defs)
        print(f"  selfcheck: {len(edges)} macro merge edges, "
              f"{len(missing)} not found verbatim in flat assigns")
        for e in list(missing)[:5]:
            print(f"    e.g. {e}")
    return 0


if __name__ == "__main__":
    sys.exit(main())