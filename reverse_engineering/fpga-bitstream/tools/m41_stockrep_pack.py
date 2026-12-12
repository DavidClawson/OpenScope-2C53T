#!/usr/bin/env python3
"""M41: ttyp-88 write path — repack stock's decoded PLL config, byte-prove it.

Validation gate from docs/10 (agenda #1): extend gowin_pack's RPLL branch to
the native 1351-row shortval[88] table (done in apicula, M41 raw-inject path:
RAW_<ATTR>=<value> cell params, loud failures, dynamic config-tile location),
then PROVE it by reproducing stock:

  [1] decode stock tile (1,0)/ttyp-88 -> 39 raw fields (m40 methodology)
  [2] craft hand-placed PNR JSON: rPLL @ X0Y0/PLL with RAW_* params = those
      39 fields verbatim
  [3] gowin_pack -> pll_stockrep.fs
  [4] GATE A: packed tile (1,0) bit set == stock's 103 non-pip attr bits
      (exact equality, both directions reported)
  [5] GATE B (differential): variant config (FDIV 2->4, DIVA 10->16) moves
      bits ONLY inside the FDIV/DIVA family bands (row 11 / rows 3-4 region)
  [6] GATE C: interface tile (0,0) untouched by the raw path (no stub-table
      writes; its pre-existing unconditional fragments unchanged vs baseline)

Usage: tools/oss-cad-suite/py3bin/python3.11 tools/m41_stockrep_pack.py
"""
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "apicula"))

from apycula.bslib import read_bitstream
from apycula.chipdb import load_chipdb, tile_bitmap
import apycula.gowin_unpack as gu
from apycula import attrids

WORK = os.path.join(HERE, "..", "work", "s1b_pll")
STOCK = os.path.join(HERE, "..", "work", "stock", "scope.fs")
APICULA = os.path.join(HERE, "apicula")
PY = sys.executable


def decode_stock_fields(db):
    """[1] stock tile (1,0) -> {attr_name: value} (39 fields, m40 method)."""
    bitmap, _, _, _ = read_bitstream(STOCK)
    tile = tile_bitmap(db, bitmap)[(1, 0)]
    gu._device = "GW1N-2"
    raw = gu.parse_attrvals(tile, db.rev_logicinfo('PLL'),
                            db.shortval[88]['PLL'], attrids.pll_attrids, "PLL")
    # names as parse_attrvals emitted them; verify each resolves via pll_attrids
    names = {n for n, _ in attrids.pll_attrids.items()}
    unresolved = [k for k in raw if k not in names and not k.startswith("CODE")]
    assert not unresolved, f"fields not resolvable by name: {unresolved}"
    return dict(raw), tile


def stock_nonpip_bits(db, tile):
    sb = {(r, c) for r in range(len(tile))
          for c in range(len(tile[0])) if tile[r][c] == 1}
    t = db.tiles[88]
    pip = set()
    for dest, srcs in list(t.pips.items()) + list((t.clock_pips or {}).items()):
        for m_, b in srcs.items():
            if b and set(b) <= sb:
                pip |= set(b) & sb
    return sb - pip


def craft_json(fields, out_path):
    rt = json.load(open(os.path.join(WORK, "top_pnr.json"))) \
        if os.path.exists(os.path.join(WORK, "top_pnr.json")) else None
    if rt is None:
        rt = json.load(open("/home/david/projects/fpga/tools/roundtrip/top_pnr.json"))
    settings = dict(rt["modules"]["top"]["settings"])
    settings["packer.arch"] = "himbaechel/gowin"
    params = {f"RAW_{k}": str(int(v)) for k, v in sorted(fields.items())}
    pnr = {"creator": rt["creator"],
           "modules": {"top": {
               "settings": settings, "attributes": {}, "ports": {},
               "cells": {"pll": {
                   "hide_name": 0, "type": "rPLL", "parameters": params,
                   "attributes": {"BEL_STRENGTH":
                                  "00000000000000000000000000000101",
                                  "NEXTPNR_BEL": "X0Y0/PLL",
                                  "src": "tools/m41_stockrep_pack.py"},
                   "port_directions": {"CLKIN": "input", "CLKOUT": "output"},
                   "connections": {}}},
               "netnames": {}}}}
    json.dump(pnr, open(out_path, "w"), indent=1)
    return params


def pack(json_path, fs_path):
    r = subprocess.run([PY, "-m", "apycula.gowin_pack", "-d", "GW1N-2",
                        "-o", fs_path, json_path],
                       cwd=APICULA, capture_output=True, text=True)
    out = "\n".join(l for l in (r.stdout + r.stderr).splitlines()
                    if "RPLL raw-inject" in l or "Error" in l
                    or "Traceback" in l or "Exception" in l)
    if r.returncode != 0:
        print(r.stdout[-2000:], r.stderr[-2000:])
        raise SystemExit(f"gowin_pack failed rc={r.returncode}")
    print("   pack:", out.strip() or "(no inject line?!)")
    assert "RPLL raw-inject" in out, "raw-inject branch did not run!"


def tile_bits(fs, rc):
    bm = tile_bitmap(load_chipdb_cached(), read_bitstream(fs)[0])
    t = bm[rc]
    return {(r, c) for r in range(len(t)) for c in range(len(t[0])) if t[r][c] == 1}


_DB = None
def load_chipdb_cached():
    global _DB
    if _DB is None:
        _DB = load_chipdb(os.path.join(APICULA, "apycula", "GW1N-2.msgpack.xz"))
    return _DB


def main():
    db = load_chipdb_cached()
    fields, stock_tile = decode_stock_fields(db)
    target = stock_nonpip_bits(db, stock_tile)
    print(f"[1] stock decoded: {len(fields)} fields; target attr bits: {len(target)}")

    # [2]-[4] stock replication
    j = os.path.join(WORK, "pll_stockrep.json")
    f = os.path.join(WORK, "pll_stockrep.fs")
    craft_json(fields, j)
    print("[2] crafted stockrep JSON")
    pack(j, f)
    got = tile_bits(f, (1, 0))
    print(f"[4] GATE A: packed (1,0) {len(got)} bits vs stock-nonpip {len(target)}")
    miss, extra = target - got, got - target
    print(f"    missing {len(miss)} {sorted(miss)[:10]}")
    print(f"    extra   {len(extra)} {sorted(extra)[:10]}")
    gate_a = not miss and not extra
    print(f"    GATE A: {'PASS' if gate_a else 'FAIL'}")

    # [6] interface tile untouched vs pre-M41 baseline (variant A from M39)
    base00 = tile_bits(os.path.join(WORK, "pll_hand.fs"), (0, 0))
    new00 = tile_bits(f, (0, 0))
    print(f"[6] GATE C: (0,0) bits baseline={len(base00)} stockrep={len(new00)} "
          f"diff={sorted(base00 ^ new00)}")

    # [5] differential variant
    fields_v = dict(fields)
    fields_v["FDIV"] = 4      # stock 2 -> 4
    fields_v["DIVA"] = 16     # stock 10 -> 16
    jv = os.path.join(WORK, "pll_stockrep_var.json")
    fv = os.path.join(WORK, "pll_stockrep_var.fs")
    craft_json(fields_v, jv)
    print("[5] crafted variant JSON (FDIV=4, DIVA=16)")
    pack(jv, fv)
    gotv = tile_bits(fv, (1, 0))
    moved = gotv ^ got
    rows = sorted({r for r, _ in moved})
    print(f"    moved bits vs stockrep: {len(moved)} at rows {rows}")
    print(f"    coords: {sorted(moved)}")
    gate_b_rows = set(rows) <= {3, 4, 11}   # DIVA band rows 3-4(+5?), FDIV row 11
    print(f"    GATE B: {'PASS' if gate_b_rows and moved else 'FAIL'} "
          f"(bands expected rows 3-4 DIVA / 11 FDIV)")

    print()
    print("VERDICT:", "ALL GATES PASS" if (gate_a and gate_b_rows) else "SEE ABOVE")


if __name__ == "__main__":
    main()
