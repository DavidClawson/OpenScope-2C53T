#!/usr/bin/env python3
"""Give our design stock's PLL settings, and prove the packed tile has them.

  stock_pll.py inject STOCK.fs PNR.json   write stock's PLL fields into the rPLL cell
  stock_pll.py verify STOCK.fs OUT.fs     the PLL tile's non-routing bits must match

The GW1N-2 PLL table is only partly understood, so the fields are copied from
stock's bitstream instead of being computed from a frequency.
"""
import json
import sys

import apycula.gowin_unpack as gu
from apycula import attrids
from apycula.bslib import read_bitstream
from apycula.chipdb import load_chipdb, tile_bitmap

PLL_TILE, PLL_TTYP = (1, 0), 88


def tile(db, fs):
    return tile_bitmap(db, read_bitstream(fs)[0])[PLL_TILE]


def fields(db, t):
    gu._device = "GW1N-2"
    raw = gu.parse_attrvals(t, db.rev_logicinfo('PLL'), db.shortval[PLL_TTYP]['PLL'],
                            attrids.pll_attrids, "PLL")
    bad = [k for k in raw if k not in attrids.pll_attrids and not k.startswith("CODE")]
    assert not bad, f"unknown PLL fields: {bad}"
    return dict(raw)


def non_routing_bits(db, t):
    on = {(r, c) for r, row in enumerate(t) for c, v in enumerate(row) if v == 1}
    d = db.tiles[PLL_TTYP]
    pip = set()
    for srcs in list(d.pips.values()) + list((d.clock_pips or {}).values()):
        for bits in srcs.values():
            if bits and set(bits) <= on:
                pip |= set(bits)
    return on - pip


def main():
    if len(sys.argv) != 4 or sys.argv[1] not in ("inject", "verify"):
        sys.exit(__doc__)
    import importlib.resources as ir
    db = load_chipdb(str(ir.files('apycula') / 'GW1N-2.msgpack.xz'))
    stock = tile(db, sys.argv[2])
    if sys.argv[1] == "inject":
        f = fields(db, stock)
        with open(sys.argv[3]) as fh:
            d = json.load(fh)
        cells = [c for m in d['modules'].values() for c in m.get('cells', {}).values() if c.get('type') == 'rPLL']
        assert len(cells) == 1, f"expected 1 rPLL cell, got {len(cells)}"
        cells[0].setdefault('parameters', {}).update({f'RAW_{k}': str(int(v)) for k, v in f.items()})
        with open(sys.argv[3], 'w') as fh:
            json.dump(d, fh)
        print(f"PLL: {len(f)} stock fields injected")
    else:
        want, got = non_routing_bits(db, stock), non_routing_bits(db, tile(db, sys.argv[3]))
        print(f"PLL tile: {len(got)} bits, stock {len(want)}; missing {len(want - got)}, extra {len(got - want)}")
        sys.exit(got != want)


if __name__ == "__main__":
    main()
