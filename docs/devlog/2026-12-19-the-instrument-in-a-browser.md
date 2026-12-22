# The instrument in a browser

*2026-12-19, no bench. Simulator: <https://davidclawson.github.io/OpenScope-2C53T/sim/>*

Two needs met this week. Metalaria wants to use the instrument in Spanish
([#124](https://github.com/DavidClawson/OpenScope-2C53T/issues/124)), and the
softkey feedback round ([#146](https://github.com/DavidClawson/OpenScope-2C53T/issues/146))
only reached people who own a unit and are willing to flash it. Both needed a
way to see our screens without the hardware.

## The real code, not a copy

The simulator is the firmware's own UI code compiled to WebAssembly: the
screens, the fonts, the LCD driver, the key handling, the measurements and the
meter's frame decoder. Only the hardware is replaced, by a fake FPGA and a fake
meter chip that send made-up data. So a layout that is wrong there should be
wrong on the instrument too.

It found three like that on the first day. The generator's "OUTPUT OFF" runs
into the bottom bar, that bar always says "Sine 1.000kHz", and the meter's
Min/Max cuts digits off instead of rounding (5.008 V shows "Min 5.007"). The
fixes are in [#158](https://github.com/DavidClawson/OpenScope-2C53T/pull/158),
waiting for a run on real hardware.

## Every text, and the room it has

![The trigger menu and the settings in English, Spanish and Russian](../screenshots/simulator-languages.png)

A translator needs to know whether a word fits. "Синхронизация" is the obvious
Russian word for "Trigger", but it needs 89 pixels and a softkey label has 75.

We didn't want to keep a list of texts by hand, so a script makes it: it presses
keys from a fresh start and follows every screen that shows something new. The
first version followed every new *combination* of settings, and after nearly
five minutes it had 184 texts and 56,000 key paths and was still growing.
Following only screens with a new *text* on them took 9 seconds and found 278.
For each one it notes the font and how many pixels there are before the next
thing on that line.

The page shows that list as a table. Type a translation and the screen changes
as you type; the row says whether it fits, and whether the font has the letters.

## What this is not

- **The instrument is still English only.** The text ids and the language
  setting come with #124. Until then the translation files are keyed by the
  English text, and a script will convert them.
- **The Spanish and Russian are AI drafts.** No native speaker has checked them.
- **The accented and Cyrillic letters are stand-ins** from Noto Sans, fitted to
  our font heights.
- **It says nothing about timing, accuracy or the analog side.**

## What you can try, with no hardware

1. Open the [simulator](https://davidclawson.github.io/OpenScope-2C53T/sim/) and
   look for a screen that confuses you. Each screen has its own link, so you can
   point at it.
2. If you speak Spanish or Russian, correct a few lines.
3. If you speak German, French, Italian, Portuguese or Ukrainian, start one. Ten
   words is a fine start.
4. If your language isn't there, tell us. The fonts can take 128 letters beyond
   the basic ones, so Chinese, Japanese and Korean need a bigger change.
