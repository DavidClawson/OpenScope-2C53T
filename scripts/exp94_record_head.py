#!/usr/bin/env python3
"""EXP-94: is the record head (samples 0..127) still bad on current main?

SCOPE_RECORD_HEAD_SKIP = 128 dates from EXP-22/42 ("the first 32-64 samples of
every record are zeros or a dropout"). EXP-53/54 later replaced that model (the
record is a rotation of one continuous segment, un-rotated at the seam when
strobed) and EXP-58 removed a stale byte at sample 0. Nothing has re-measured
the head since.

Detector: for a pure sine, x[n] = c*x[n-1] - x[n-2] with c = 2cos(w). The
prediction error is ~quantisation noise on a clean stretch and large at a
dropout, a run of zeros or a seam. Samples 0 and 1 use the backward form.
A sample is a DEFECT when |error| > max(K * robust sigma, FLOOR counts).
Defects are counted per 128-sample block; block 0 is what HEAD_SKIP discards.

Records come from `spi3 frame` (the committed record every consumer reads),
one per distinct even generation. Three sets:
  strobed   NORMAL, level inside the signal: records the FPGA handed over (ord=1)
  freerun   AUTO, level off the signal: roll reads (ord=0); EXP-53 predicts a
            real seam at the FPGA's write pointer, so this is a POSITIVE CONTROL
            for the detector on hardware
  injected  the strobed records with samples 10..49 zeroed: must flag block 0

  python3 scripts/exp94_record_head.py --scope /dev/ttyACM0 --jds /dev/ttyUSB0 \
      --out reverse_engineering/captures/exp94
"""
from __future__ import annotations

import argparse
import json
import os
import re
import sys
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bench import JDS6600, Scope  # noqa: E402

N = 1024
BLOCK = 128
K = 8.0          # robust sigmas
FLOOR = 6.0      # counts: never flag below this (8-bit quantisation, ~50-count sine)


def read_frame(sc: Scope):
    out = sc.cmd("spi3 frame")
    m = re.search(r"FRAME gen=(\d+) coherent=(\d) .* ord=(\d)", out)
    if not m:
        return None
    body = out.split("CH1 (1024 bytes):")[1].split("CH2")[0]
    v = [int(x, 16) for line in body.splitlines() if ":" in line
         for x in line.split(":", 1)[1].split()]
    if len(v) != N or m.group(2) != "1":
        return None
    return int(m.group(1)), int(m.group(3)), np.array(v, dtype=np.float64)


def collect(sc: Scope, n: int, want_ord: int | None, timeout_s: float = 120.0):
    recs, gens, seen = [], [], set()
    t0 = time.time()
    while len(recs) < n and time.time() - t0 < timeout_s:
        f = read_frame(sc)
        if f is None:
            continue
        gen, ordv, x = f
        if gen in seen or gen % 2:
            continue
        seen.add(gen)
        if want_ord is not None and ordv != want_ord:
            continue
        recs.append(x)
        gens.append(gen)
        time.sleep(0.05)
    return np.array(recs), gens


def errors(x: np.ndarray) -> np.ndarray:
    y = x - x.mean()
    a, b, c_ = y[1:-1], y[2:], y[:-2]
    c = float(np.dot(a, b + c_) / max(np.dot(a, a), 1e-9))   # LS estimate of 2cos(w)
    e = np.empty(N)
    e[2:] = y[2:] - c * y[1:-1] + y[:-2]
    e[0] = y[0] - c * y[1] + y[2]          # backward form for the first two
    e[1] = y[1] - c * y[2] + y[3]
    return e


def defects(x: np.ndarray) -> np.ndarray:
    e = errors(x)
    sigma = 1.4826 * np.median(np.abs(e - np.median(e)))
    return np.abs(e) > max(K * sigma, FLOOR)


def summarise(name: str, recs: np.ndarray) -> dict:
    per_block = np.zeros(N // BLOCK, dtype=int)       # defect samples per block, summed
    recs_hit = np.zeros(N // BLOCK, dtype=int)        # records with >=1 defect in block
    first_idx = []
    rails = {"head_zero_or_255": 0, "body_zero_or_255": 0}
    for x in recs:
        d = defects(x)
        for b in range(N // BLOCK):
            k = int(d[b * BLOCK:(b + 1) * BLOCK].sum())
            per_block[b] += k
            recs_hit[b] += k > 0
        idx = np.flatnonzero(d)
        first_idx.append(int(idx[0]) if idx.size else -1)
        rails["head_zero_or_255"] += int(((x[:BLOCK] == 0) | (x[:BLOCK] == 255)).sum())
        rails["body_zero_or_255"] += int(((x[BLOCK:] == 0) | (x[BLOCK:] == 255)).sum())
    return {"set": name, "records": int(len(recs)),
            "defect_samples_per_block": per_block.tolist(),
            "records_with_defect_per_block": recs_hit.tolist(),
            "first_defect_index": first_idx, **rails,
            "span_min": int(recs.min()) if len(recs) else None,
            "span_max": int(recs.max()) if len(recs) else None}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--scope", default="/dev/ttyACM0")
    ap.add_argument("--jds", default="/dev/ttyUSB0")
    ap.add_argument("--out", required=True)
    ap.add_argument("--n", type=int, default=40)
    ap.add_argument("--freq", type=float, default=400.0)
    ap.add_argument("--timebase", default="10", help="reg 0x01 code, hex (10 = 12.5 kS/s)")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)

    sc, j = Scope(a.scope), JDS6600(a.jds)
    pre = {"version": sc.cmd("version").splitlines()[2].strip()}
    sc.cmd(f"fpga scope timebase {a.timebase}")
    sc.cmd("fpga scope vdiv 1 6")
    j.waveform("sine", 1); j.freq(a.freq, 1); j.amp(2.0, 1); j.offset(0.0, 1)
    j.output(True, False)
    pre["timebase"] = sc.cmd("fpga scope freq 1").splitlines()[1].strip()

    # level inside the signal: mid of an AUTO record, through the UI's level map
    sc.trigger_mode("auto"); time.sleep(1.5)
    _, _, x = read_frame(sc)
    want = (x.min() + x.max()) / 2 + 28
    lvl = int(round((want - 128) / 1.52))
    pre["level_inside"] = sc.trigger_level(lvl).strip().splitlines()[1]

    sc.trigger_mode("normal"); time.sleep(1.5)
    e0 = int(re.search(r"PC0 edges: (\d+)", sc.cmd("status")).group(1))
    strobed, g_s = collect(sc, a.n, want_ord=1)
    e1 = int(re.search(r"PC0 edges: (\d+)", sc.cmd("status")).group(1))
    pre["pc0_edges_during_strobed"] = e1 - e0

    # level off the signal (comparator well above the top), AUTO: roll reads only
    pre["level_off"] = sc.trigger_level(60).strip().splitlines()[1]
    sc.trigger_mode("auto"); time.sleep(2.0)
    freerun, g_f = collect(sc, a.n, want_ord=0)

    injected = strobed.copy()
    injected[:, 10:50] = 0.0

    res = {"pre": pre, "detector": {"K": K, "FLOOR": FLOOR, "BLOCK": BLOCK},
           "sets": [summarise("strobed", strobed), summarise("freerun", freerun),
                    summarise("injected", injected)]}
    np.savez_compressed(os.path.join(a.out, "records.npz"), strobed=strobed.astype(np.uint8),
                        freerun=freerun.astype(np.uint8), gens_strobed=g_s, gens_freerun=g_f)
    with open(os.path.join(a.out, "summary.json"), "w") as f:
        json.dump(res, f, indent=1)
    sc.trigger_level(0); sc.trigger_mode("auto")
    print(json.dumps(res["pre"], indent=1))
    for s in res["sets"]:
        print(f"{s['set']:9s} n={s['records']:3d} span {s['span_min']}..{s['span_max']}  "
              f"recs w/ defect per block {s['records_with_defect_per_block']}  "
              f"defect samples {s['defect_samples_per_block']}  "
              f"0/255 head {s['head_zero_or_255']} body {s['body_zero_or_255']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
