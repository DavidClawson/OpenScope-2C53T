# PR #41 bench run — unit #1, 2026-12-15

Image: `guest-coldtrace-meter` built from main `e17736f` + PR #41 `9084eff`
(Build `Dec 15 2026 18:20:11`, gcc 14.2.1), installed with `scripts/cdc_flash.py`
(fwapply; reset, re-enumeration and build string confirmed by the script).

`bench.json` / `bench.md` hold only the last `bench_remote_protocol.py` step run
(the script rewrites them per run); every step is summarised here.

| Step | Result |
|---|---|
| info | PING `OpenScope Dec 15 2026 18:20:11`, protocol 1, STATUS mode scope, 0 stalls, 0 heals |
| crumbs | last install completed (code 170); `usbstat` stalls 0, heals 0 |
| press | no-press control: two screenshots identical (CRC 71675D73); BUTTON MENU changed the screen (`press_*.png`) |
| meter | JDS6600 CH1 on the meter jacks, DC V: +2 V → GET_METER 2.009 V, −4 V → −4.046 V; identical to `meter dump` and to the v0.5.0 release the same afternoon; update_count advancing |
| regression | trigger 21/21, mask 10/10, coupling 17/17 (`../../regression/2026-12-15_pr41_trial/`) |
| soak, heal off | 8 MB `flash dump` in 1 KB requests, 37 KiB/s, no wedge. The script reports "CONTROL FAILED" because it predates #83 and expects the heal-off control to wedge; after #83 not wedging is the correct result |
| soak, heal on (default) | 8 MB via `scripts/flash_backup.py` (#40), 232 s, 35 KiB/s, byte-complete; `usbstat` after: stalls 0, heals 0, send_err 0, dropped_closed 2 (writes between script connections, port closed) |

A first meter attempt read ~0 V at every level: the JDS output had been
disconnected from the meter leads (bench wiring, confirmed by the operator), not
a firmware fault.
