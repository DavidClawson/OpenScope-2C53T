#!/usr/bin/env python3
"""Check every demo screen of the web simulator.

For each entry in screens.json: the PC build runs it, it draws something, a
second run gives the same pixels, no popup is left over it, and no two entries
give the same screen (a key script that stopped working would show the screen it
started from). If the
browser build exists, its pixels must match the PC build's.
"""
import json
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
SHOTS = HERE / "build/shots"
SIM_JS = HERE / "build/site/sim.js"
SIZE = 320 * 240 * 3


def run(cmd):
    r = subprocess.run([str(c) for c in cmd], capture_output=True, text=True, timeout=60)
    if r.returncode:
        raise RuntimeError(f"{' '.join(map(str, cmd))}: {r.stderr.strip()[-300:]}")


def pixels(path):
    data = path.read_bytes()[-SIZE:]
    assert len(data) == SIZE, f"{path} is short"
    return data


def popup_left(px):
    """The scope popup's orange border, seconds after the last key."""
    row = [px[(102 * 320 + x) * 3:][:3] for x in range(62, 258)]
    return all(r > 200 and 100 < g < 190 and b < 60 for r, g, b in row)


def check(screen, tmp):
    keys, sid = screen["keys"].split(), screen["id"]
    try:
        for n in "ab":
            run([SHOTS, tmp / f"{sid}.{n}.ppm", *keys])
        a, b = (pixels(tmp / f"{sid}.{n}.ppm") for n in "ab")
        web = None
        if SIM_JS.exists():
            run(["node", HERE / "render.mjs", SIM_JS, tmp / f"{sid}.rgb", *keys])
            web = pixels(tmp / f"{sid}.rgb")
    except (RuntimeError, subprocess.TimeoutExpired, AssertionError) as e:
        return sid, None, [str(e)]
    bad = []
    if len({a[i:i + 3] for i in range(0, SIZE, 3)}) < 4:
        bad.append("nearly blank")
    if popup_left(a):
        bad.append("a popup never went away")
    if a != b:
        bad.append("two runs differ")
    if web is not None and web != a:
        n = sum(a[i:i + 3] != web[i:i + 3] for i in range(0, SIZE, 3))
        bad.append(f"browser build differs in {n} pixels")
    return sid, a, bad


def ch1_trace_rows(px):
    """Rows of the plot (18..185) holding a CH1-yellow pixel."""
    rows = set()
    for y in range(18, 186):
        for x in range(320):
            r, g, b = px[(y * 320 + x) * 3:][:3]
            if r > 200 and g > 200 and b < 80:
                rows.add(y)
                break
    return rows


def scale_check(tmp):
    """The fixed-scale grid means the badge (#146). Preset 0 puts a 10 Vpp
    sine on CH1, whose badge reads 5V on the default range: CH2 off, the trace
    must be 2 divisions (21 px each on this layout) tall, centred on the plot's
    middle row (102). Negative control: on Autofit the same check must FAIL,
    or it is not measuring the scale."""
    out = []
    for name, keys, want in (("fixed", ["ch2", "ch2"], True),
                             ("autofit", ["menu-hold", "ok", "ok", "menu", "menu", "ch2", "ch2"], False)):
        f = tmp / f"scale-{name}.ppm"
        run([SHOTS, f, *keys, "2000"])
        rows = ch1_trace_rows(pixels(f))
        if not rows:
            out.append(f"{name}: no CH1 trace found")
            continue
        divs = (max(rows) - min(rows) - 1) / 21     # less the 2 px line
        mid = (max(rows) + min(rows)) / 2
        ok = abs(divs - 2.0) < 0.15 and abs(mid - 102) <= 3
        if ok != want:
            out.append(f"{name}: {divs:.2f} div centred on row {mid:.0f} "
                       f"({'should' if want else 'should not'} be 2.00 div on row 102)")
        else:
            print(f"ok   scale {name}: {divs:.2f} div, centre row {mid:.0f}")
    return out


def time_check(tmp):
    """The time/div is a round step and the grid means it (#146). Preset 0's
    CH1 is a 2 kHz sine; the default timebase reads 100us, so a period
    (500 us) must be 5 divisions = 160 px between rising crossings of the
    centre row. At the old one sample a column (128 us/div) it was 125 px."""
    f = tmp / "time.ppm"
    run([SHOTS, f, "ch2", "ch2", "2000"])
    px = pixels(f)
    col = []
    for x in range(320):
        ys = [y for y in range(18, 186)
              if px[(y * 320 + x) * 3] > 200 and px[(y * 320 + x) * 3 + 1] > 200
              and px[(y * 320 + x) * 3 + 2] < 80]
        col.append(sum(ys) / len(ys) if ys else None)
    ups = [x for x in range(1, 320) if col[x] is not None and col[x - 1] is not None
           and col[x - 1] > 102 >= col[x]]     # rows grow downwards
    gaps = [b - a for a, b in zip(ups, ups[1:]) if b - a > 20]
    if not gaps:
        return [f"time: no full period found (crossings {ups})"]
    if any(abs(g - 160) > 3 for g in gaps):
        return [f"time: periods {gaps} px, should be 160 (5 div at 100us)"]
    print(f"ok   time: period {gaps} px = 5 div")
    return []


def vpos_check(tmp):
    """Vertical position (#146): Arrows on Position, UP x5 moves CH1 up one
    division (21 px), DOWN x5 brings it back to the middle row (102). The
    trace's centre is the measure, as in scale_check; the unmoved case is the
    control there."""
    out = []
    for name, extra, want in (("up", ["up"] * 5, 102 - 21),
                              ("up-down", ["up"] * 5 + ["down"] * 5, 102)):
        f = tmp / f"vpos-{name}.ppm"
        run([SHOTS, f, "ch2", "ch2", "move", "move", *extra, "2000"])
        rows = ch1_trace_rows(pixels(f))
        if not rows:
            out.append(f"vpos {name}: no CH1 trace found")
            continue
        mid = (max(rows) + min(rows)) / 2
        if abs(mid - want) > 2:
            out.append(f"vpos {name}: centre row {mid:.0f}, should be {want}")
        else:
            print(f"ok   vpos {name}: centre row {mid:.0f}")
    return out


def main():
    screens = json.loads((HERE / "screens.json").read_text())
    failed, seen = 0, {}
    with tempfile.TemporaryDirectory() as t, ThreadPoolExecutor(6) as pool:
        for sid, px, bad in pool.map(lambda s: check(s, Path(t)), screens):
            if px is not None and px in seen:
                bad.append(f"same picture as {seen[px]}")
            seen.setdefault(px, sid)
            print(f"{'FAIL' if bad else 'ok  '} {sid}{': ' + '; '.join(bad) if bad else ''}")
            failed += bool(bad)
    with tempfile.TemporaryDirectory() as t:
        for e in scale_check(Path(t)) + time_check(Path(t)) + vpos_check(Path(t)):
            print(f"FAIL scale {e}")
            failed += 1
    print(f"{len(screens) - failed}/{len(screens)} screens pass; browser build "
          f"{'compared' if SIM_JS.exists() else 'NOT BUILT, not compared'}")
    return bool(failed)


if __name__ == "__main__":
    sys.exit(main())
