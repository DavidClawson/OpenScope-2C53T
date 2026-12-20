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
| `sim_text.c` | nothing: it wraps `fonts/font.c` to swap in translations |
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

## Languages

The page can show the instrument in another language, and has a table for
writing one. How to help with that: [translations/](../../translations/README.md).

The firmware itself is English only for now (issue #124). Here `sim_text.c` swaps
each text as it is drawn, so no firmware file knows about it:

- **The key is the English text** in the source, or its `snprintf` format, until
  the firmware has text ids.
- **`find_texts.py`** makes the list at build time. It presses keys until no
  screen shows anything new, and notes each text's font and the room it has.
- **`glyphs.h`** has the letters beyond ASCII, for Windows-1252 and Windows-1251.
  They come from Noto Sans, fitted to the firmware's font heights, so they are a
  good guide to widths but not the final lettering. `gen_glyphs.py` makes it.
- **`check_translations.mjs`** (part of `make test`) fails on a missing `%s` or a
  letter the fonts don't have. Texts that are too wide are only listed.

## Adding things

- **A demo screen:** a line in `screens.json`, with the keys that lead to it
  from a fresh start. Its `id` is also its link: `#trigger`.
- **A language:** a line in `translations/languages.json`. Its letters must be in
  one of the two code pages; a third needs a run of `gen_glyphs.py`.
- **The link step says a function is missing:** the UI now calls something new
  in a hardware driver. Add a stand-in to `sim_hw.c`.
