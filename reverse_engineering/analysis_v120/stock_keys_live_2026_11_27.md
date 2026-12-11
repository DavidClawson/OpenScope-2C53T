# What each key does on a running stock unit (live, 2026-11-26 and 27)

Not static analysis: this is what one retail unit running stock V1.2.0 did when its keys
were pressed, read from its RAM over USB with the case closed
([fnirsi-2c53t-link](https://github.com/Metalaria/fnirsi-2c53t-link), a read-only HID
interface added to stock's own image). Offsets are into the state structure at
`0x200000F8`, as in [STATE_STRUCTURE.md](STATE_STRUCTURE.md).

## How it was taken

A host tool asked for one key every 5 s, wrote the request in the log, and logged every
change it saw, reading these blocks about every 65 ms:

| Block | Bytes |
|---|---|
| Signal generator settings | `0x20000F50`, 10 bytes (`+0xE58`) |
| Meter state | `+0xF2D` (menu entry), `+0xF2E` (function), `+0xF36` (variant), `+0xF3C` (HOLD) |
| UI | `+0xF60` to `+0xF6B` |
| Arrow keys' mode | `+0x354` |
| Oscilloscope state | `+0x00` to `+0x37` |

Each row below says where it comes from: **keys** is a change logged after the request
for that key; **owner** is what the owner saw at the unit, with no log behind it; **not
asked** means the key was not in that mode's log. "Nothing" means no change in the
blocks above and the link not lost. It does not say the key did nothing else. All
presses are short unless said. The logs:
[`sessions/2026-11-26_keys/`](https://github.com/Metalaria/fnirsi-2c53t-link/tree/main/sessions/2026-11-26_keys)
(the six `guided_*` files).

Rows marked **by hand, 2026-12-04** are from a later session on the same unit: the owner
pressed the key at the unit and the bytes were read over the link right after it
([`sessions/2026-12-04_key_orders/before_flash.txt`](https://github.com/Metalaria/fnirsi-2c53t-link/blob/main/sessions/2026-12-04_key_orders/before_flash.txt)).
The image on the unit that day was stock with the link's patch 8 and its options. Against
stock, byte for byte, nothing differs in the handler of PRM (`0x0800D548` to
`0x0800D6AB`), in those of MOVE and SELECT held (`0x0800E2F4` to `0x0800E4F3`), in the
meter's task (`0x0803DAC0` to `0x0803E3F3`) or anywhere below `0x0800A9C2`, where
`0x080098F2` is. In the handler of TRIGGER held (from `0x0800E4F4`) two bytes differ,
at `0x0800E5F8` and `0x0800E5FC`: they set the row the generator's list of waveforms
opens at.

The key that this document calls **blue** is the one in the middle of the arrows.

## Multimeter

| Key | What it did | From |
|---|---|---|
| RIGHT, LEFT | `+0xF2D` one up, one down, going round at both ends (7 to 0, 0 to 7) | keys |
| MOVE | The other variant of the entry, both ways: DC and AC voltage in entry 1 (`+0xF2E` 1 and 2, `+0xF36` 1 and 2), continuity and diode in entry 2 (`+0xF2E` 3 and 4, `+0xF36` 2 and 1) | keys |
| AUTO | Back to entry 0, Automatic, from entry 1 and from entry 2 | keys |
| blue | `+0xF3C` (HOLD) 0 to 1 | keys |
| PRM | `+0xF3D` 0 to 1, and back to 0 at the next press: a relative reading (below). In the logs above it showed as nothing: `+0xF3D` is not among the bytes they read | by hand, 2026-12-04 |
| SELECT, TRIGGER, SAVE, CH1, CH2, UP, DOWN, MENU | Nothing | keys |
| MENU held a few seconds | The screen where the mode is chosen (below) | owner |

Entering an entry with RIGHT or LEFT, the log has: entry 1 with function 1 (DC Voltage)
and variant 1; entry 2 with function 3 (Continuity) and variant 2; entry 7 with function
10 (Large DC current) and variant 1.

### PRM: a relative reading (2026-12-04)

In DC Voltage (entry 1), with a full-scale sine of 3.0 V at 400 Hz from the instrument's
own generator on the leads:

| | `+0xF3C`, `+0xF3D` | `+0xF38` | `+0xF30` | The owner, at the screen |
|---|---|---|---|---|
| Before | 0, 0 | 1 (V) | 1.5064 | not noted |
| PRM | 0, 1 | 0 | not logged | The unit changes to mV; between -0.1000 and -0.3000 mV |
| PRM again | 0, 0 | not read | not read | 1.5064 V |

So `+0xF3D` is 1 while the relative reading is on, next to HOLD at `+0xF3C`. 0 is not
among the codes [STATE_STRUCTURE.md](STATE_STRUCTURE.md) has for `+0xF38`; the three
boxes' unit codes there have 0 for mV.

From stock's code, and run in emulation on RAM of this unit, not read on the unit: the
handler of PRM stores 1 in `+0xF3D`, copies the reading at `+0xF30` to `+0xF40` and
zeroes `+0xF30`; with `+0xF3D` set, the handling of the meter chip's next frame leaves in
`+0xF30` the reading less the float at `+0xF40` (`0x080098F2` reads both). On RAM showing
9.199 V, PRM and then the same frame again left 0.0.

Only DC Voltage, at that one input, was tried.

## Signal generator

`+0xF69` is a level: 0 the list of waveforms, 1 the list of settings, 2 a value being
edited.

| `+0xF69` | Key | What it did | From |
|---|---|---|---|
| 0 | UP, DOWN | The waveform `+0xE59` one down, one up | keys |
| 0 | blue | `+0xF69` 0 to 1 | keys |
| 0 | MENU, RIGHT, LEFT | Nothing | keys |
| 1 | UP, DOWN | `+0xF6B` 2 to 0, 0 to 2. 1 was not seen: with the waveform that was selected the screen draws the duty row in grey, and it was not tried with another | keys |
| 1 | blue | `+0xF69` 1 to 2 | keys |
| 1 | MENU | `+0xF69` 1 to 0 | keys |
| 1 | RIGHT, LEFT | Nothing | keys |
| 2 | LEFT, RIGHT | The digit being edited, in the high nibble of `+0xF6B`: LEFT one up (0, 1, 2), RIGHT one down | keys |
| 2 | UP, DOWN | With `+0xF6B` low nibble 0: the frequency `+0xE5C` plus and minus one unit of that digit (1, 10 and 100 Hz logged) | keys |
| 2 | MENU | `+0xF69` 2 to 1 | keys |
| any | SELECT, AUTO, SAVE | Nothing seen on the screen | owner; not asked |
| any | MENU held a few seconds | The screen where the mode is chosen | owner |
| 0 | blue held | The output `+0xE58` 1 to 0, and 0 to 1 | keys, 2026-12-10 and 2026-12-11 |

In one log of two the request for LEFT at level 2 was followed by no change, and UP and
DOWN after it changed the frequency by 1.

## Held keys (2026-12-04)

Each held by hand for about a second, one after another, and the mode `+0xF68` read
after each.

| Key held | Pressed in | `+0xF68` after it | From |
|---|---|---|---|
| MOVE | the oscilloscope | 1, the multimeter. The owner: it comes up in Automatic | by hand, 2026-12-04 |
| SELECT | the multimeter | 2, the oscilloscope | by hand, 2026-12-04 |
| TRIGGER | the oscilloscope | 3, the signal generator | by hand, 2026-12-04 |
| blue | the signal generator | Not read. The generator's output `+0xE58` read 0 before and 1 after. A count of the codes that stock's key scan found, kept by the HID link's patch, had one of code 23 ([`sessions/2026-12-11_key_watch/`](https://github.com/Metalaria/fnirsi-2c53t-link/tree/main/sessions/2026-12-11_key_watch)) | by hand, 2026-12-11 |

How long a key has to be held was timed on MENU the same day, by reading the key
scan's own bytes about every 2 ms while the owner held it, twice
([`menu_held.txt`](https://github.com/Metalaria/fnirsi-2c53t-link/blob/main/sessions/2026-12-04_held_key_scope_frequency/menu_held.txt)).
While MENU is down the scan's word at `0x20002D56` has its bit 9 and the byte at
`0x20002D61` counts, one every 10.0 ms. The click's counter `0x20002D67` is first read
non-zero together with that count at 71, 700 ms after the count's first reading in one
hold and 701 ms in the other; it reads 1 to 10 over the next 100 ms and then 0. The
count went on to 108 and to 164, until the key was let go, and the click's counter did
not start again. That is the 70 of the static notes at 10 ms a scan: 0.7 s, and one
event for a hold. What the screen did in those two holds was not noted.

## The screen where the mode is chosen

The link is lost while this screen is up (stock stops answering there), so nothing of it
is in a log. The owner, at the unit in Spanish: LEFT and RIGHT move between four modes,
in this order going right: multimeter, oscilloscope, signal generator, settings; the
blue key enters the one shown.

## Oscilloscope

`+0x354`: the low nibble is what the arrow keys do, and bit 7 the channel UP and DOWN
act on.

| Key | What it did | From |
|---|---|---|
| SELECT | `+0x354` low nibble 0, 1, 2, 0 | keys |
| MOVE | With both channels on: bit 7 of `+0x354` (`0x00` / `0x80`, `0x01` / `0x81`, `0x02` / `0x82`). With CH1 alone: nothing | keys |
| RIGHT, LEFT, nibble 0 | The time base `+0x2D` one index down, one up | keys |
| UP, DOWN, nibble 0 | The range of the channel bit 7 names (`+0x02` or `+0x03`) one index up, one down | keys |
| RIGHT, LEFT, nibble 1 or 2 | The horizontal position `+0x1A` one up, one down, and `+0x20` with it | keys |
| UP, DOWN, nibble 1 | The vertical position of the channel bit 7 names (`+0x04` or `+0x05`) one up, one down | keys |
| UP, DOWN, nibble 2 | The trigger level `+0x1C` one up, one down, whichever channel bit 7 names (trigger on CH1) | keys |
| blue | `+0x2E` 1 to 0 (stopped), and 0 to 1 | keys |
| AUTO | A sequence of steps in `+0x2F`, as logged: `01`, `02`, `03`, `11`, `12`, `13`, `FF`, 0 with CH1 alone (5.69 s); `01`, `02`, `03`, `11`, `21`, `32`, `F3`, `FF`, 0 with both channels on (7.20 s) | keys |
| CH1, CH2, TRIGGER, PRM | The link is lost 1.4 to 2.3 s after the request; a MENU press after each brought it back 2.5 to 3.1 s after its request. (That was the link of those days. Later it stays, and what these keys and MENU put up is the next section) | keys |
| SAVE | Not asked: it stores a capture | not asked |

The trigger level also moved without UP and DOWN in nibble 2: with the range and with
the position of CH1, the trigger's channel, and not with CH2's.

## Oscilloscope: the panels and the menu (2026-12-04 and 2026-12-10)

Two later sessions on the same unit, by then with a link that stays while a panel or
the menu is up. The tool named a key every 6 s, the owner pressed it at the unit, and
every change in the blocks read was logged. Besides the blocks above the tool read
`+0xF60` to `+0xF6F` and `+0x230` to `+0x25F`, and on 2026-12-10 `+0x38` to `+0x4F` as well
(without `+0x3D` and `+0x45`, which count by themselves). The logs:
[`sessions/2026-12-04_panel_keys/`](https://github.com/Metalaria/fnirsi-2c53t-link/tree/main/sessions/2026-12-04_panel_keys)
(the panels of CH1, CH2 and the trigger) and
[`sessions/2026-12-10_menu_keys/`](https://github.com/Metalaria/fnirsi-2c53t-link/tree/main/sessions/2026-12-10_menu_keys)
(MENU's list and its other panels, PRM's panel, CH2's rows). Both channels were on unless
a row says otherwise. The image on the unit was stock V1.2.0 with the link's patch 9;
every key was pressed by hand.

No photograph of the screen was taken in either session. The names used for the eight
entries of the menu are stock's English labels, which its table of the menu's texts
(`0x0804C804`, eight for each language) has in this order at `0x0804C824` to
`0x0804C840`: Display Mode, Cursor Measurement, Parameter Measurement, CH1 Settings, CH2
Settings, Trigger Settings, Persistence, Mathematics.
Entries 2 to 5 are confirmed by the keys that put the same panels up; that the others
are in that order on the screen was not checked.

In the last column **keys** is a change logged after that key was pressed, with the
session's date where there are two. **emulated** was not pressed on the unit: it is
stock's own handler for the key, from the unmodified V1.2.0 image, run in an emulator
on RAM as stock's start-up code leaves it, with the bytes of that row written first.
Every row marked keys was run that way too and the emulator changed the same bytes
(for the cursors, the same byte `+0x23A`; the numbers written with it depend on the
settings).

### The four bytes

| Byte | What it held | From |
|---|---|---|
| `+0xF68` | 9 while the menu or a panel is up, 2 again when it is closed | keys |
| `+0xF69` | The level: 0 the menu's list, 1 a panel, 2 the grid of the measurements | keys |
| `+0xF6A` | Low four bits: on the list, the entry the cursor is on; in a panel, which panel it is (0 to 7 in the order above). High four bits: 0, 1 and 2 on the unit; in the code of the routine that draws the list (`0x08012DE0`, six entries at a time) they are the first entry drawn | keys; code for what the high bits are |
| `+0xF6B` | The row of the panel the cursor is on, from 0. On the grid: low four bits the channel's row of the panel (0 CH1, 1 CH2), high four bits the cell | keys |

### Getting in and out

| Where | Key | What it did | From |
|---|---|---|---|
| The oscilloscope | MENU | `+0xF68` 2 to 9, the other three bytes 0: the list | keys, five times |
| The oscilloscope | CH1, CH2, TRIGGER, PRM | `+0xF68` to `+0xF6B` from `02 00 00 00` to `09 01 0N 00`, N = 3, 4, 5, 2: the panel of that entry | keys (CH1, CH2, TRIGGER 2026-12-04; CH2, PRM 2026-12-10) |
| The list | DOWN, eight times from the top | `+0xF6A` `01 02 03 04 05 16 27`; the eighth changed nothing | keys |
| The list | UP, seven times from the bottom | `+0xF6A` `26 25 24 23 22 11 00` | keys |
| The list | blue | `+0xF69` 0 to 1 and nothing else, with `+0xF6A` `00`, `01`, `16` and `27` | keys |
| The list | MENU | `+0xF68` 9 to 2 | keys |
| A panel that the list led to (entries 0, 1, 6, 7) | MENU | `+0xF69` 1 to 0 and `+0xF6B` to 0: back to the list, `+0xF68` still 9 | keys, once in each |
| A panel that a key put up (CH1, CH2, TRIGGER) | MENU | `02 00 00 00`: everything closed | keys |
| The grid, its panel put up by PRM | MENU | `09 02 02 50` to `02 00 00 00`, and from `09 02 02 01`: everything closed, not back to the panel | keys, twice |
| The grid, its panel reached from the list | MENU | `+0xF69` 2 to 1 | emulated |

What tells the two cases of MENU apart, in the emulator, is `+0x355`: CH1, CH2, TRIGGER
and PRM store 1 there, MENU from the oscilloscope leaves it as it was, and with it at 1
MENU closes everything and puts it back to 0. `+0x355` was not among the bytes read on
the unit. The emulator also has `+0xF6B` put to 0 on the way in by any of those five
keys and on the way back to the list, and stock's handlers inside a panel going by the
low four bits of `+0xF6A` alone: the same changes with the high four at 0, 1 and 2.

### Inside each panel

| Panel (`+0xF6A` low four bits) | Key | What it did | From |
|---|---|---|---|
| Display Mode (0) | DOWN | `+0xF6B` 0 to 1 | keys |
| Display Mode (0) | blue, twice on row 0 and twice on row 1 | `+0x34` 0 to 1 and back, on either row | keys |
| Cursor Measurement (1) | blue, twice on row 0 | `+0x23A` 0 to 1 with numbers written after it (below), and `+0xF69` read 2 at that read and 1 again at the next, 72 ms later; then `+0x23A` 1 to 0 | keys |
| Cursor Measurement (1) | blue, twice on row 1 | `+0x23A` 0 to 2 with other numbers written; then 2 to 0 | keys |
| Parameter Measurement (2) | DOWN | `+0xF6B` 0 to 1: the row of CH2 | keys |
| Parameter Measurement (2) | blue, on row 0 and on row 1 | `+0xF69` 1 to 2: the grid of that channel | keys |
| The grid | blue, twice on a cell | One bit of the 16-bit word at `+0x4C` (CH1's row) or `+0x4E` (CH2's), the bit of the cell's number, off and on again | keys on cells 0, 4 and 5 of CH1 and 0 of CH2; the twelve cells of both emulated |
| The grid | RIGHT | The cell four up: `+0xF6B` `00` to `40` | keys, once; emulated from every cell: nothing from cells 8 to 11 |
| The grid | DOWN | The next cell: `+0xF6B` `40` to `50` | keys, once; emulated from every cell: nothing from cells 3, 7 and 11 |
| CH1 Settings (3), CH2 Settings (4) | DOWN | `+0xF6B` 0 to 1, to 2, to 3; in CH1's a fourth DOWN changed nothing | keys (CH1 2026-12-04, CH2 2026-12-10) |
| CH1 Settings (3) | blue on row 0 | CH1 off: `+0x14` 3 to 2, `+0x15` `02` to `12`, the trigger's channel `+0x16` 0 to 1 and bit 7 of `+0x354` set. Again, CH1 on: `+0x14` 3, `+0x15` `02`; `+0x16` and that bit stayed as they were | keys, 2026-12-04 |
| CH2 Settings (4) | blue on row 0 | CH2 off: `+0x14` 3 to 1, `+0x15` `02` to `01`; and back. With CH2 off, DOWN and UP changed nothing, and the blue key after them switched CH2 on | keys, 2026-12-04 |
| CH1 Settings (3), CH2 Settings (4) | blue, twice on rows 1, 2 and 3 | The probe `+0x06` / `+0x07`, the coupling `+0x00` / `+0x01` and the FFT flag `+0x0A` / `+0x0B`, each changed and changed back | keys (CH1 2026-12-04, CH2 2026-12-10) |
| Trigger Settings (5) | blue on row 0, three times | The mode `+0x17` 1 to 2, to 0, to 1 | keys, 2026-12-04 |
| Trigger Settings (5) | blue on row 1, twice | The edge `+0x18` 0 to 1 and back | keys, 2026-12-04 |
| Trigger Settings (5) | DOWN from row 1 | Row 2 with both channels on; nothing with CH2 off | keys, 2026-12-04 |
| Persistence (6) | blue, twice on each of rows 1, 2 and 3 | `+0x3C` 0 to the row's number, and back to 0 | keys |
| Persistence (6) | blue on row 0 | Nothing | emulated |
| Mathematics (7) | blue, twice with `+0xF6B` 1 | `+0x35` 0 to 1 and back | keys |
| Mathematics (7) | RIGHT with `+0xF6B` 1 | `+0xF6B` 1 to 5 | keys |
| Mathematics (7) | blue, twice with `+0xF6B` 5 | `+0x35` 0 to 5 and back | keys |
| Mathematics (7) | DOWN, RIGHT, blue elsewhere | DOWN takes `+0xF6B` from 0 up to 8 one at a time, RIGHT adds four from 1 to 4, and the blue key stores in `+0x35` the number in `+0xF6B`, 1 to 8, or 0 when it is that already; nothing with `+0xF6B` 0 | emulated |

From the oscilloscope's screen the five keys MENU, blue, blue, MENU and MENU, ordered
one after another, left `+0x34` at 1, and the same five again left it at 0 (2026-12-10;
2026-12-11 as well,
[`sessions/2026-12-11_component/`](https://github.com/Metalaria/fnirsi-2c53t-link/tree/main/sessions/2026-12-11_component)).
With it 1 and both channels on, the owner's photographs of the screen show one curve,
CH2 against CH1: a rise from the lower left and then flat, with a 1N4148 one day and a
red LED the other behind 2 kohm on the generator's sine, CH1 before the resistor and CH2
on the part.

With `+0xF6B` written beyond the rows a panel has, the emulator's blue key stores that
number as it would a row's: 4 or 5 in `+0x3C` from Persistence, 9 and over in `+0x35`
from Mathematics, and from row 4 of a channel's panel it changes `+0x08` / `+0x09`, the
"20M limit" bytes of [`docs/re/parity2_static.md`](../../docs/re/parity2_static.md).
That page has from the code the last row DOWN reaches in each panel (the table at
`0x0800B1F0`: 1, 1, 1, 3, 3, 2, 3, 8), that row 4 of a channel's panel cannot be
reached, and that the row of a channel's panel does not advance while the channel is
off. Where a key was pressed at such a limit the unit did the same: CH1's panel stopped
at row 3, and CH2's did not leave row 0 with CH2 off. In the other panels DOWN was not
pressed on the last row of that table.

### The cursors' numbers

`+0x232` to `+0x238` read -75, 75, 50 and -50 as four signed 16-bit numbers in every
log of 2026-12-10, before the cursors had been switched on and after. When they were
switched on the oscilloscope was at 2 ms per division, with CH1 at 200 mV per division
and its position `+0x04` at -100.

| Blue key | Written with `+0x23A` | As 32-bit floats |
|---|---|---|
| Row 0 (`+0x23A` to 1) | `+0x23C`, `+0x240`, `+0x244`, `+0x254`, and `02 02 02` at `+0x258` to `+0x25A` | -6.0, 6.0, 12.0 and 83.33 |
| Row 1 (`+0x23A` to 2) | `+0x248`, `+0x24C`, `+0x250`, and `01` at `+0x25B` | 1.2, 400.0 and 800.0 |

Those numbers fit cursors at those four positions if a division is 25 columns wide and
25 counts high: -75 and 75 columns at 2 ms a division are -6 ms and 6 ms, 12 ms apart,
and one over 12 ms is 83.33 Hz; 50 and -50 counts over a zero at -100 are 150 and 50
counts, which at 200 mV a division are 1.2 V and 400 mV, 800 mV apart. Which unit each
float is in was not read anywhere else. Switching the cursors off again changed `+0x23A`
alone: the numbers stayed.

## Not covered

- A long press of any key but MENU, MOVE, SELECT and TRIGGER, and the blue key in the
  generator; what MENU's does only as the owner saw it. Only MENU's hold was timed.
- PRM in the multimeter in any function but DC Voltage.
- What each row of the menu's panels and each cell of the grid is called on the screen,
  and what the settings do to the trace: no screen was looked at in those two sessions.
- UP and LEFT inside the panels the list leads to and on the grid; the blue key on the
  first row of Persistence and of Mathematics; six of the eight places of Mathematics
  and all but four cells of the grid. Those are emulated or not looked at.
- The arrows with the cursors on (`+0x354` nibble 3).
- The trigger on CH2.
- One unit, one firmware version, the instrument's language set to Spanish.
