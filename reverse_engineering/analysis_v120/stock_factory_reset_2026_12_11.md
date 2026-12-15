# What stock's Factory Reset does, by its code and in emulation (2026-12-11)

Not done on a unit. This is `APP_2C53T_V1.2.0_251015.bin` read in a disassembly, and its
own key handlers and settings saver run in an emulator (Unicorn) on the unmodified image,
with every RAM write and every flash operation logged. Addresses are flash addresses
(the application is linked at `0x08007000`); `ms` is the state structure at `0x200000F8`,
as in [STATE_STRUCTURE.md](STATE_STRUCTURE.md). The page it ends in is the one
[factory_cal_truth_2026-08-14.md](factory_cal_truth_2026-08-14.md) section 4 describes.

It was read to add a second confirmation in front of it
([fnirsi-2c53t-link](https://github.com/Metalaria/fnirsi-2c53t-link), `--reset-twice`),
and the emulation is in that repository's tests (`test/test_link_emu.py`, which runs
stock's handlers with a hook on the saver). Each statement below says where it comes
from: **code** was read, **emulation** was run.

## The keys that reach it

In Settings (`ms[0xF68]` = 4) the seventh setting is Factory Reset. `ms[0xF69]` is the
level (0 the list, 1 a setting's options), the low four bits of `ms[0xF6A]` the setting
and `ms[0xF6B]` the option the cursor is on. The handler of the blue key is at
`0x0800BD60`, and its part for mode 4 at `0x0800BE86` (code):

```
0800bea4: it eq; cmpeq r1, #1; beq.w 0x800c346   the seventh setting, from the list:
0800c346: movs r0, #1; strb.w r0, [r5, #0xf6b]    its options open with the cursor on the second
0800beac: cmp r1, #2; bne.w 0x800c58a             from among the options only:
0800beb8: tbh [pc, r0, lsl #1]                    by the setting; the seventh to 0x800c57a
0800c57a: ldrb.w r0, [r5, #0xf6b]; cmp r0, #0
0800c580: beq.w 0x800cb48                         the first option
0800c584: movs r0, #0 ... strb.w r0, [r5, #0xf69] the second: back to the list
0800cb48: movs r0, #0; bl 0x80293bc               the settings saver, with r0 = 0
```

- The handler was run from each of the 56 places the cursor can be given (two levels,
  seven settings, four options). It reaches the saver from one of them, the first option
  of the seventh setting, and with `r0 = 0`. (emulation)
- Up and down among the two options (handlers `0x0800A148` and `0x0800A900`) stop at the
  first and at the second. (emulation)

So by the keys: the blue key on Factory Reset, which opens its two options with the
cursor on the second; up; the blue key.

## What the saver does with 0

`0x080293BC` is the routine every save goes through; the power key's handler
(`0x08009FE0`) calls it with `0x55`. Run with 0 and with `0x55` on the same RAM
(emulation, RAM writes logged):

- With 0 it first writes defaults into the state, 23 stores: `ms[0x00..0x0B]`, `0x14`,
  `0x16..0x18`, `0x1A..0x1D`, `0x2D`, `0x34..0x35`, `0x3C`, `0x48`, `0x4C..0x4F`,
  `0x232..0x23A`, `0x354`, `0xE58..0xE61` but its two spare bytes (the generator: output
  on, waveform 0, 1000 Hz, duty 50, amplitude 30) and `0xF60..0xF65`.
- None of the 23 is in `0x20000358`-`0x2000044A` (`ms[0x260..0x352]`), the tables the
  saver packs into the page from `0x38` on. The calibration table that goes to the page
  is the one in RAM, as in any other save.
- The page's first byte is `0xAA` where a save with `0x55` puts `0x55`. With RAM that
  already held the defaults, the page's bytes `0x2C` and `0x31` were the only others to
  differ between the two.

## The next power-on

```
0802cd92: ldr  r0, [r4, #0]            r4 = the page
0802cd98: uxtb r1, r0
0802cd9a: cmp  r1, #0x55
0802cda0: beq.n 0x802cdae              0x55: load the page
0802cda2: cmp  r1, #0xaa
0802cda4: bne.w 0x802d198              neither
0802cda8: movs r1, #8
0802cdaa: strb.w r1, [sl, #0xf68]      0xAA: mode 8, then the same load
0802cdae: ...                          the load
```

- With `0x55` the page is loaded. With `0xAA` mode 8 is stored first and the page is
  loaded by the same instructions. (code)
- With any other first byte it branches to `0x0802D198`. That path was not read here; the
  sentinel test that `factory_cal_truth` 4.3 quotes is at `0x0802D19E`. (code)
- In mode 8 the up and down keys step the language byte, `ms[0xF60]` (the code at
  `0x0800AB12` and `0x0800A340`, in emulation of the key handlers). Mode 8 has not been
  seen on a unit.

## How a save rewrites the page when it is not blank

`factory_cal_truth` 4.1 has the loop at `0x08029AEC`, which programs 512 bytes without an
erase. It is where the scan before it ends when it finds nothing programmed; that scan
(`0x08029AC4`) goes over the first 256 half-words of the page's copy and leaves for
`0x08029B06` at the first one that differs (code). Run with the page programmed and the
flash registers logged (emulation), the saver took that other path:

- It has read the whole page first, 1024 half-words from `0x08006000` to `0x080067FE`,
  into a buffer of 2048 bytes at `0x200022C8`.
- One erase, of `0x08006000`.
- 1024 half-words programmed through `0x08035AFC`: the first 512 bytes are the new ones
  and the other 1536 are the page's own as read.

The 512 new bytes are staged in a block the saver takes from the heap at its start
(`0x080293F4`: `mov.w r0, #512; bl 0x803acfc`), the allocator the display task takes its
band buffers from (`0x08010EA4`). The structure is 304 bytes; in emulation those were the
only bytes written to the block, so `0x130`-`0x1FF` of the page gets what the block held
before. (code, emulation)

On one unit (read over USB with the link, two dumps a day apart with saves in between):
`0x200`-`0x7FF` of the page was `0xFF` in both; the calibration table (`0x38`-`0x12F`) was
identical in both; and the 168 bytes of `0x140`-`0x1E7`, past the structure, went from
`0xFF` to zeros and a few RGB565 pixel values. So the SHA-256 of the whole page is not a
fingerprint of a unit's calibration.

## Not established

- Any of it on a unit: Factory Reset has not been pressed on the unit this was written
  beside.
- What the path at `0x0802D198` does with a first byte that is neither `0x55` nor `0xAA`.
- What mode 8 draws, and how it is left.
