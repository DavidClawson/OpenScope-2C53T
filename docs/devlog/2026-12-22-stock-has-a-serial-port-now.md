# Stock has a serial port now

*2026-12-22. Read from the binaries only. Nothing here has been run on a device.*

A community member told us FNIRSI has released **V1.3.0** for the 2C53T (build
`261211`, dated 2026-12-16). We compared it with V1.2.0. Short version: it
doesn't change our plans, but it taught us something about calibration.

## What didn't change

The FPGA bitstream is byte-identical, and so are the bytes that load it. The app
still links at `0x08007000`. Everything we know about the capture hardware
still applies.

FNIRSI's changelog covers the rest: a freeze in Single mode, screenshot and
signal generator fixes, grid brightness, reworked translations, and a charging
screen that turns itself off.

## What the changelog doesn't mention

V1.3.0 adds a USB serial port with eight commands:

| Command | What it does |
|---|---|
| `*IDN?`, `IDN-FNIRSI?` | identify the unit |
| `PAGE?`, `PAGE:OSC` | read the current screen, switch to the scope |
| `CAL:OFFS:CALC`, `CAL:OFFS?` | start the offset calibration, read its progress |
| `CAL:AMP:CALC`, `CAL:AMP?` | start the amplitude calibration, read the result |

It uses USB ID `2e3c:5740`, the same as OpenScope's shell, so our scripts can
mistake one for the other. They need to check who answered.

## The calibration was there all along

`CAL:OFFS:CALC` posts the same event as **holding AUTO**, and V1.2.0 has that
too. The routine steps through ten ranges and adjusts entries in the same table
we have been calling factory calibration.

Our README says no firmware we hold computes those values. For the offset table,
that looks wrong. If it holds up, a unit that lost its calibration page could
rebuild that part by going back to stock and holding AUTO with the probes
removed ([#28](https://github.com/DavidClawson/OpenScope-2C53T/issues/28)).

The amplitude calibration is new, and no button starts it. It averages eight
readings per channel, compares them with a fixed 15000, and rejects anything
outside 12000 to 18000. It must expect a specific input signal, and we don't
know which.

## What we haven't checked

- Whether the rebuilt offset table matches a unit's original one, and when
  stock saves it to flash. The test: back up the page, hold AUTO, compare.
- Going from V1.3.0 to OpenScope and back.

Until then: **back up your calibration page before changing firmware, and don't
send the `CAL` commands.**

<details><summary>Addresses, for anyone following along</summary>

V1.3.0 `.bin` sha256 `74e5d92e6027907ff72f0625ed0dc67f575d224d02dbfac91ba554e74b4d7bd9`

| What | V1.2.0 | V1.3.0 |
|---|---|---|
| FPGA bitstream | `0x08051D19` | `0x08054B61` |
| Button tables (15 short, 15 long) | `0x08046528` | `0x08049170` |
| Event handler table | `0x08046548` (23) | `0x08049190` (24) |
| Offset calibration, event 16 | `0x0800DF58` | `0x0800E0D4` |
| Amplitude calibration, event 24 | none | `0x0800D940` |
| Serial command table | none | `0x0804E940` |
| USB mode switch (off, serial, file sharing) | none | `0x08030164` |

</details>
