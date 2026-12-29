# EXP-105 — Does holding AUTO on stock rebuild the calibration table?

- **Date:** prepared 2026-12-23, run 2026-12-29
- **Unit:** bench unit #1
- **Build:** stock V1.2.0 (`APP_2C53T_V1.2.0_251015.bin`), read back with the v0.6.0-rc3 `caldump` image;
  `make guest-coldtrace-calerase` for `cal backup` / `erase` / `restore`
- **Status:** PASS (parts 0, 1 and 2), one unit

## 1. Problem
A unit's calibration page (`0x08006000`) has been treated as impossible to recreate (#28).
Stock's code says otherwise for the table in it. Does the routine give a unit its own
factory values back?

### What the code says (V1.2.0, read only)

| Step | Where |
|---|---|
| Hold AUTO posts event 16. It returns at once unless the unit is in scope mode (`ms[0xF68] == 2`), then sets the progress byte `ms[0x30]` to 1 | `0x0800DF58` |
| The scope task averages 500 samples per channel and compares the mean with a target | `0x08022AF0` on |
| Baseline entries are moved until the trace sits at ADC code **28**, upper entries until it sits at **228** | constants `-28.0`, `-228.0` at `0x08022E80` |
| An entry is left alone when the mean is -0.1 to +0.3 codes from the target. Beyond 1.5 codes it moves 8 DAC codes per ADC code | `0x0802389C`, `0x08023228` |
| Writes: banks 0 and 1 (both endpoints) at `0x08023240`; bank 2 baseline at `0x08022CF6`, `0x08022DC2`, `0x080238A4`; bank 2 upper at `0x080238E2` | |
| Ten ranges, both channels: 2 x 3 x 10 x 2 = **all 120 table entries** | |
| Nothing is written to flash here. The settings saver `0x080293BC` packs the RAM table into the page, called with `0x55` by the power key (`0x08009F8A`, `0x08009FE0`) and by the auto-off timer (`0x0804072C`), and with 0 by Factory Reset (`0x0800CB48`) | |

So the table should reach flash at a **normal power-off**, and be lost on a pinhole reset.

While it runs, stock shows "Awaiting auto-correction..." (`0x0801C93A`) and ignores the keys
(`0x08040074`). The box going away is the end.

A blank page makes stock load its built-in defaults (`0x0802D19E`), which is what a unit that
lost its page starts from.

### What emulation says

`scripts/stock_hold_auto_emu.py` runs stock's own loader and calibration code on a simulated
front end whose true values are a real unit's page. It tests the algorithm, not the hardware.

| Start and conditions | Entries within 8 of the truth | Finished |
|---|---|---|
| blank page (defaults), unit #1's page as the truth | 18 → **120** of 120, worst 2 | yes |
| same with unit #3's or maksidze's page as the truth | 23 → 120, 16 → 120 | yes |
| starting from unit #1's own table | 120 → 120, worst 1 | yes |
| noise of 6 codes rms | 120, worst 4 | yes |
| **2 ADC codes of voltage left on the inputs** | **0**, all about 16 off | **yes** |
| CH2 stuck at mid-scale | CH2 entries ruined | never |
| front end with inverted polarity (control) | 18 | never |

So a voltage on the input spoils the whole table and nothing on the screen says so. And if the
box never goes away, leave with the **pinhole**: POWER would save the half-done table.

## 2. Hypothesis
Holding AUTO with nothing connected re-measures the table, and the result is this unit's
factory table to within the routine's own step.

Judged on the 120 table entries (page `0x038`-`0x127`), pass mark fixed before the run:

- **True:** page C differs from page B somewhere, and at least 108 of 120 entries are within
  8 DAC codes (one ADC code) of page A.
- **False:** C differs from B, and fewer than 108 are within 8.
- **VOID:** C's table is identical to B's. The routine didn't run or wasn't saved. That is
  not a perfect score.

Two different units can't pass by chance: unit #1 against unit #3 has 27 of 120 within 8,
against maksidze's 20 of 120 (median differences 32 and 23).

## 3. Procedure

### Part 0: prove the way back, before stock is involved
`cal restore` has never been run on a unit.

1. Flash caldump, save **page A**. Check its table against
   `archive/factory_cal/unit1_mcu_settings_page_0x08006000.bin`. Copy A to a second disk.
   **Stop if A is not a good page.**
2. Flash the `calerase` image. `cal backup`, then `cal status`: `match : yes`, and the CRC is
   page A's.
3. `cal erase CONFIRM`, then `cal status`: live page blank, backup still valid.
4. `cal restore CONFIRM`, then `cal status`: `match : yes`, CRC as in step 2.

**If 4 fails, stop.** Page A goes back over ROM DFU (install.md, needs the case open).

### Part 1: from the factory table
Flash everything through the factory `IAP` drive. Leave caldump as in
[install.md](../install.md), step 4. Run `cal_usb_backup.py` for every page.

1. (Page A is saved, part 0.)
2. Flash stock V1.2.0. Let it start, touch nothing, unplug USB, power off with POWER.
3. Flash caldump, save **page B**.
4. Flash stock V1.2.0. Disconnect both probes, go to scope mode, let it warm up 10 minutes.
   Hold AUTO and film the screen. Wait for the "Awaiting auto-correction..." box to go away;
   how long that takes is unknown.
5. Unplug USB and power off with POWER. **No pinhole reset.**
6. Flash caldump, save **page C**.
7. Repeat 4 to 6 for **page D**, to see how repeatable the routine is.

```
python3 scripts/cal_page_decode.py --diff A.bin C.bin
python3 - A.bin C.bin <<'PY'
import struct, sys
a, b = (struct.unpack_from("<120H", open(f, "rb").read(), 0x38) for f in sys.argv[1:])
d = [abs(x - y) for x, y in zip(a, b)]
print("changed", sum(x > 0 for x in d), " within 8:", sum(x <= 8 for x in d), "/ 120  max", max(d))
PY
```

### Part 2: from a lost page
Only if part 1 passed.

1. Flash `calerase`. `cal status`: the backup is still valid with page A's CRC. If it isn't,
   stock overwrote it: stop. `cal restore force CONFIRM`, then `cal erase CONFIRM`, then
   `cal status`: blank.
2. Flash stock V1.2.0. It may ask for the language. Don't hold AUTO. Unplug USB, power off with
   POWER. Flash caldump, save **page E**: this should be stock's defaults.
3. Flash stock again, probes off, 10 minutes to warm up, hold AUTO, wait for the box to go away,
   unplug USB, power off with POWER. Flash caldump, save **page F**.
4. Put page A back: flash `calerase`, `cal restore force CONFIRM`, `cal status`: `match : yes`.
   Then flash the normal image. **Never leave `calerase` on the unit.**

Page F against page A is judged like page C. **Only a pass here supports recovery steps on #28.**

| precondition | expected | measured |
|---|---|---|
| page A's table = the archived one | 0 of 240 bytes differ | 0 of 240 (7 settings bytes differ, `0x03`-`0x16`) |
| `cal_usb_backup.py` exit status, every page | 0 | 0 on all six |

## 4. Control

| control | expected | measured | passed? |
|---|---|---|---|
| B against A: stock ran and saved, AUTO not held | table identical, some settings bytes changed | table identical; 2 bytes changed (`0x184`, `0x18C`) | yes |

| E against A: stock really started from its defaults | table differs, 18 of 120 within 8 | 114 of 120 differ, 18 within 8, max 115 | yes |

If B's table differs from A's, stock changes it by itself and C proves nothing: VOID.
If no settings byte changed either, there is no sign that stock saved: check that first.

## 5. Results

All six pages were read by `caldump` (v0.6.0-rc3) with `cal_usb_backup.py`, which reads twice and
checks the device's CRC. Unit #1, inputs empty, USB straight into the PC.

### Part 0: erase and restore
| Step | live page | backup | match |
|---|---|---|---|
| before | `C221D02A` | `C221D02A` (already there) | yes |
| `cal backup` | `C221D02A` | `C221D02A` | yes |
| `cal erase CONFIRM` | blank (`F154670A`) | `C221D02A` | no |
| `cal restore CONFIRM` | `C221D02A` | `C221D02A` | **yes** |

The W25Q backup then survived three runs of stock, and `cal restore force CONFIRM` worked twice
more (before part 2, and at the end).

### Parts 1 and 2: the table against page A

| Page | How | Box on screen | changed | within 8 of A | max | median |
|---|---|---|---|---|---|---|
| B (`40C9AE2D`) | stock, AUTO not held | - | 0 | 120 | 0 | 0 |
| C (`D0007FF5`) | from A, 10 min warm, hold AUTO | ~1.5 min | 48 | **117** | 19 | 0 |
| D (`096F6B82`) | from C, no warm-up wait (unit warm) | ~1.5 min | 56 | **120** | 5 | 0 |
| E (`39D19E7D`) | blank page, stock, AUTO not held (asked for the language) | - | 114 | 18 | 115 | -7.5 |
| F (`E816EB24`) | from E, 10 min warm, hold AUTO | ~4-5 min | 96 | **116** | 11 | 0 |

Times are the user's reading of the screen.

- C's three entries over 8 (`0x062` +9, `0x0B2` -18, `0x0DA` -19) were back in D (1708, 3304,
  3302 against 1705, 3304, 3304): run-to-run scatter.
- F's four entries over 8 are neighbours, `0x03E`-`0x04A`, all 10 or 11 **low** (A 1716/1710/1709/1709,
  F 1705/1700/1698/1698). They started about 110 below; the routine seems to stop just short when it
  comes from below. Not tested with a second AUTO.
- |F - A| over the 120 entries: 0 (24), 1 (37), 2 (26), 3 (20), 4 (4), 5 (4), 7 (1), 10 (1), 11 (3).

Pages: `local/bench/2026-12-28/A.bin`-`F.bin` (private repo). Page A was put back at the end.

## 6. Blind spots
- Part 1 starts from a good table, so on its own it does not show recovery from a lost page.
- If all entries are off by about the same amount, suspect a voltage on the input or drift since
  the factory. The table can't tell those two apart.
- The table only positions the trace. Volts per division, the meter and the page's other bytes
  are not covered.
- Whether FNIRSI uses this routine at the factory, and at what temperature, is unknown. A drift
  since then looks the same as an inaccurate routine; page D separates that from noise only.

## 7. Conclusion
**Holding AUTO on stock V1.2.0 with the inputs empty rebuilds the 120-entry table to this unit's
factory values, from its own table and from a blank page.** Both runs from a good table and the run
from defaults met the pass mark fixed beforehand (117, 120 and 116 of 120 within 8; 108 needed).

Also established: `cal backup` / `erase` / `restore` work on hardware, and stock saves the table at a
normal power-off.

Not established: any unit but #1; whether a second AUTO closes F's four low entries; anything
about volts per division, the meter or the rest of the page; and whether the result holds with a
voltage on the input (emulation says it would silently not).
