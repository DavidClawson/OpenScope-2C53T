# EXP-105 — Does holding AUTO on stock rebuild the calibration table?

- **Date:** prepared 2026-12-23, not run yet
- **Unit:** bench unit #1
- **Build:** stock V1.2.0 (`APP_2C53T_V1.2.0_251015.bin`), read back with the v0.6.0-rc3 `caldump` image
- **Status:** OPEN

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
Flash everything through the factory `IAP` drive. Leave caldump as in
[install.md](../install.md), step 4. Run `cal_usb_backup.py` for every page.

1. Flash caldump, save **page A**. Check its table against
   `archive/factory_cal/unit1_mcu_settings_page_0x08006000.bin`. Copy A to a second disk.
   **Stop if A is not a good page.**
2. Flash stock V1.2.0. Let it start, touch nothing, unplug USB, power off with POWER.
3. Flash caldump, save **page B**.
4. Flash stock V1.2.0. Disconnect both probes, go to scope mode, let it warm up 10 minutes.
   Hold AUTO. Film the screen: what it shows, how long it takes and how it ends are unknown.
   Don't touch anything until it is clearly done.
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

To undo: page A goes back over ROM DFU (install.md, needs the case open).

| precondition | expected | measured |
|---|---|---|
| page A's table = the archived one | 0 of 240 bytes differ | |
| `cal_usb_backup.py` exit status, every page | 0 | |

## 4. Control

| control | expected | measured | passed? |
|---|---|---|---|
| B against A: stock ran and saved, AUTO not held | table identical, some settings bytes changed | | |

If B's table differs from A's, stock changes it by itself and C proves nothing: VOID.
If no settings byte changed either, there is no sign that stock saved: check that first.

## 5. Results

## 6. Blind spots
- **Unit #1 starts with a good table.** Passing shows that the routine lands on the factory
  values, not that it gets there from a lost page, where stock starts from its built-in
  defaults. That needs a second run from the default table before anyone is told to rely on it.
- The table only positions the trace. Volts per division, the meter and the page's other bytes
  are not covered.
- Whether FNIRSI uses this routine at the factory, and at what temperature, is unknown. A drift
  since then looks the same as an inaccurate routine; page D separates that from noise only.

## 7. Conclusion
