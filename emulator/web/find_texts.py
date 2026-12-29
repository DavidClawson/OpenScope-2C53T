#!/usr/bin/env python3
"""List every text the simulator can be made to show -> build/site/texts.json.

Presses keys from a fresh start, follows every screen that shows something new,
and notes for each text: where it is, the font, how many pixels it may take,
and the keys that lead there. Nothing is maintained by hand, so the list
follows the firmware. The key is the English text in the source: a literal or
an snprintf format.
"""
import json
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
SRC = HERE / "../../firmware/src"
KEYS = "menu menu-hold ok down up right left move select trigger prm ch1 ch2 auto save".split()
SIGNALS = (1, 3)            # besides the default signal: nothing new further in
MAX_KEYS = 14
CONV = re.compile(r"%[-+ #0-9.lhz]*[a-zA-Z]|%%")
# Not words: units, and what is printed on the instrument.
KEEP = re.compile(r"(CH[12]|[kKMmun]?(Hz|Ohm|V|A|F|W|s)|Vpp|Vrms|Vdc|Vac|dV|dt|dB\w*|[AD]CV?|us|usmp|cnt|px|div|"
                  r"OpenScope|2C53T|X-Y|FFT|pt|OL|SPI3|ATO|ATC|ok)(?![A-Za-z])")


def literals():
    """Every string literal in the firmware code that draws text."""
    out = set()
    files = [p for d in ("ui", "tasks", "dsp", "drivers", "util") for p in (SRC / d).glob("*.c")] + [SRC / "main.c"]
    for p in files:
        text = re.sub(r"/\*.*?\*/", " ", p.read_text(encoding="utf-8"), flags=re.S)
        for m in re.finditer(r'"(?:[^"\\\n]|\\.)*"(?:\s*"(?:[^"\\\n]|\\.)*")*', text):
            s = "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', m[0]))
            out.add(s.replace('\\"', '"').replace("\\\\", "\\"))
    return out


def drawn_literals():
    """Texts handed straight to a drawing or popup call. The crawler can't reach
    all of them: some need a fault, half an hour, or a full memory."""
    out = set()
    call = re.compile(r'(?:font_draw_string\w*|scope_show_popup|popup_and_redraw|snprintf)\(([^;]*?)\);', re.S)
    for p in [*(SRC / "ui").glob("*.c"), SRC / "tasks/input_handler.c"]:
        if p.name in ("drawstat.c", "charge_screen.c"):
            continue
        text = re.sub(r"/\*.*?\*/", " ", p.read_text(encoding="utf-8"), flags=re.S)
        for m in call.finditer(text):
            out.update(re.findall(r'"((?:[^"\\\n]|\\.)*)"', m[1]))
    bench = re.compile(r"%0?\d*l?X|DEMO|SPI3|SWEEP|WFALL|PC12|PIN SWEEP|pk bin|FAIL %lu|OK:%u|SM:|AF:|github|DavidClawson|ST7789V|AT32F403A|stk:")
    return {s for s in out if is_words(s) and not bench.search(s)}


def is_words(s):
    return re.search(r"[A-Za-z]{2}", KEEP.sub(" ", CONV.sub(" ", s))) is not None


def look(path):
    r = subprocess.run([HERE / "build/shots", "texts", *path], capture_output=True, text=True, timeout=60)
    if r.returncode:
        return path, None, []
    shots = [[json.loads(l) for l in block.splitlines()] for block in r.stdout.split("\n\n")]
    # What makes a screen worth following: a text in a new place, or the menu's
    # cursor on a new row. Not new numbers, and not a new mix of known things.
    last = shots[-2]
    title = max(last, key=lambda t: (t["font"], -t["y"]), default={"en": ""})["en"]
    marks = {(t["en"], t["x"], t["y"]) for t in last if is_words(t["en"])}
    marks |= {(title, t["x"], t["y"]) for t in last if t["en"] == ">"}
    return path, marks, shots


def main():
    known = literals()
    texts, marks, runs = {}, set(), 0
    todo = [(), ("power",), *((f"signal={n}",) for n in SIGNALS)]
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        while todo:
            new = []
            for path, seen, shots in pool.map(look, todo):
                runs += 1
                fresh = False
                for after, t in ((i, t) for i, shot in enumerate(shots) for t in shot):
                    # the text itself, and words put into it ("Pick" in "%s >")
                    for en in (t["en"], *t["args"].split("\x1f")):
                        if en not in known or not is_words(en):
                            continue
                        inner = en != t["en"]
                        fresh |= en not in texts
                        uses = texts.setdefault(en, {})
                        use = uses.get((t["font"], inner))
                        slack = t["room"] - (t["w"] if inner else 0)
                        if use is None or slack < use["slack"]:     # the tightest place
                            new_use = {k: t[k] for k in ("font", "w", "room", "size", "args")}
                            new_use.update(slack=slack, keys=" ".join(path), after=50 + 100 * after)
                            if t["alt"] >= 0:       # the font it falls back to when too wide
                                new_use["alt"] = t["alt"]
                            if inner:
                                new_use["in"] = t["en"]
                            elif use:
                                new_use["args"] = max(use["args"], t["args"], key=len)
                            uses[t["font"], inner] = new_use
                        elif not inner and len(t["args"]) > len(use["args"]):
                            use["args"] = t["args"]                 # the longest values seen
                if seen is not None and path != ("power",) and (fresh or not seen <= marks):
                    marks |= seen
                    if len(path) < MAX_KEYS:
                        new += [(*path, k) for k in KEYS]
            todo = new
            print(f"{runs} key paths, {len(texts)} texts", file=sys.stderr)
    rows = [{"en": en, "uses": [{k: v for k, v in u.items() if k != "slack"} for _, u in sorted(uses.items())]}
            for en, uses in texts.items()]
    rows += [{"en": s, "uses": []} for s in sorted(drawn_literals() - set(texts))]
    Path(sys.argv[1]).write_text(json.dumps(rows, ensure_ascii=False, indent=0) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
