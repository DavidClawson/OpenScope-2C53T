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
    print(f"{len(screens) - failed}/{len(screens)} screens pass; browser build "
          f"{'compared' if SIM_JS.exists() else 'NOT BUILT, not compared'}")
    return bool(failed)


if __name__ == "__main__":
    sys.exit(main())
