# 2026-12-15 — softkey UI P2 (scope, slice 1) on unit #1

Image: `guest-coldtrace` from branch `feat/scope-softkeys-p2`, Build Dec 15 2026 19:20:07,
installed with `cdc_flash.py` from the #41 trial image (both images passed
`test_ramfunc_isolated.py --check-bin`).

## Regression: GREEN 3/3

| Suite | Result | What it drove through the new keys |
|---|---|---|
| trigger | PASS (364 s) | shell only (`fpga scope ...`); unchanged by the softkeys |
| mask | 10/10 | H: `measure(measure)->stop True`, `measure/mask->EMPTY focus vdiv` (Measure menu: Stop fail, Mask clear) |
| coupling | 17/17 | every coupling change via CHn menu -> Coupling; probe via CH1 menu -> Probe (x1 -> x10 -> x1) |

Logs: `SUMMARY.txt`, `trigger.log`, `mask.log`, `coupling.log`.

## Menu walk (button handler, `ui dump` readback)

Trigger > / Back, Measure > / Cursors / Back, CH2 -> channel menu, Coupling AC then DC
(relay readback AGREE both times), CH2 again -> off (selection moves to CH1), CH2 -> on
with its menu, View x5 wraps to Time. All as designed.

## Level -> 50% (not covered by the suites)

JDS CH1 201.2 Hz, 2.0 Vpp sine into scope CH1, range 5.

| Step | Reading |
|---|---|
| CH1 record span | codes 64..165, middle 114 -> expected reg 0x08 code 114 + 28 = 142 |
| Level parked above the signal (`fpga scope level 100`), NORMAL | code 0xFE; capture generation frozen (18488 -> 18488 over 3 s) |
| Trigger > , Level | `trigger level 11 -> reg 0x08 code 0x8E` = 142, exact |
| After | generation advancing (18500 -> 18524 over 3 s) |

Restored afterwards: AUTO, level 0, JDS output off.

## Screenshots

The bars were checked from region screenshots (`screenshot.py --region`, CRC-verified).
The first image showed two defects, fixed before this run: a lit softkey was ~3% brighter
than an unlit one in the default theme (now a highlight-colour rule and value), and
"1:637mV" read as a decimal (now a coloured channel badge, the selected channel underlined).
