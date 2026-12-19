# The web simulator

OpenScope's screens and keys in a browser, with no hardware and nothing to
install for the person looking at it.

The current `main` runs at <https://davidclawson.github.io/OpenScope-2C53T/sim/>.
Merging to `main` publishes it (`.github/workflows/pages.yml`).

It is the firmware's own code compiled to WebAssembly: everything in `src/ui`,
the fonts, the LCD driver, the key handling, the measurements, the meter's
frame decoder, and the display and input tasks from `main.c`. What it replaces
is the hardware:

| File | Stands in for |
|---|---|
| `sim_rtos.c` | FreeRTOS: the tasks run as coroutines on a millisecond clock |
| `sim_lcd.c` | the ST7789 panel behind `drivers/lcd.c` |
| `sim_hw.c` | the FPGA, the meter chip, the battery: made-up signals and readings |
| `sim_main.c` | `main()`, and the functions the page calls |
| `shim/` | the FreeRTOS and AT32 headers |

Use it to look at layouts, text and menus. It says nothing about timing,
accuracy or anything electrical. It uses the release image's build flags, plus
`FPGA_METER_SUBMODES` so that every meter function can be reached. Settings are
not saved.

## Build

The browser version needs [Emscripten](https://emscripten.org) (checked with
7.0.5). The ARM toolchain and the AT32 and FreeRTOS trees are not needed.

```bash
cd emulator/web
make serve      # build, then http://localhost:8253
make test       # every demo screen, on the PC build (needs only gcc)
```

If the browser version has been built, `make test` also runs it under Node and
compares its pixels with the PC build's.

`build/site/` is the whole page: plain files, for any web server.

## Screenshots from the command line

```bash
make native
build/shots out.ppm trigger             # press TRIGGER, save the screen
build/shots out.ppm signal=3 menu 2000  # nothing connected, MENU, wait 2 s
```

## Adding things

- **A demo screen:** a line in `screens.json`, with the keys that lead to it
  from a fresh start. Its `id` is also its link: `#trigger`.
- **The link step says a function is missing:** the UI now calls something new
  in a hardware driver. Add a stand-in to `sim_hw.c`.
