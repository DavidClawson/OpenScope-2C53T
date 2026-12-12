# The multimeter's MAX, MEAN and MIN boxes: the routine, its one call, how often it runs (2026-12-12)

`APP_2C53T_V1.2.0_251015.bin` read in a disassembly, the routine run in an emulator
(Unicorn) on RAM read from a running unit, and two counts taken on that unit. Addresses
are flash addresses (the application is linked at `0x08007000`); `ms` is the state
structure at `0x200000F8`, as in [STATE_STRUCTURE.md](STATE_STRUCTURE.md), whose rows
`+0xF48` to `+0xF5C` are the boxes' floats, decimals and unit codes. Each statement says
where it comes from: **code**, **emulation**, **unit**.

It was read to draw something else in that place
([fnirsi-2c53t-link](https://github.com/Metalaria/fnirsi-2c53t-link), `--meter-trend`: a
graph of the last readings where the three boxes are).

## The one call

The display task has one function for the place, `0x08010E70`, and it does nothing
unless `ms[0xF68]` is 1 (the multimeter). (code)

```
08010e7a: ldrb.w r0, [r0, #0xf68]; cmp r0, #1; bne.n 0x8010f5a
08010e82: r4 = 0x20008350                  the band
08010e8a: strh 10, 184, 300, 52            x, y, width, height at [r4, #0..#6]
08010ea4: bl 0x803acfc                     width * height * 2 bytes; the result to [r4, #8]
08010eae: beq.n 0x8010f5a                  no buffer: leave
08010eb0: ...                              the buffer cleared
08010f0a: bl 0x801cab0                     the routine of the three boxes
08010f0e: bl 0x8042ee0                     what it returned is not used
```

- `0x0801CAB0` is called from that one place. (code: one `bl` to it in the image)
- So the place is painted whole, as one band of 300 x 52 at (10, 184), at each call.
  The functions after it in the image have the same shape for other places and other
  modes: `0x08010F68` and `0x08011048` for mode 4, with bands (0, 0, 268, 20) and
  (0, 24, 108, 216). (code)

## The routine

`0x0801CAB0`, in order (code; run in emulation over a whole-screen band with RAM of the
unit, the frame, the three labels and the three values come out in those places):

- `0x0801FFCC` with (10, 184, 300, 52), a pointer into the image (`0x0804DE88`) and
  `0xFFFF`: the frame of the three boxes.
- For each box, its label from the table at `0x0804C3D8`, by the language (Chinese, or
  MAX, MEAN, MIN), drawn by the text routine `0x0800F154` in a box of 100 x 20 with the
  20 px font (`0x20001144`) and colour `0x6BB0`.
- For each box whose float is finite and whose decimals are 0 to 4, its value:
  `0x08045D70` makes the float a double, `0x080073B4` formats it into `0x20008360` with
  one of `%.0f%s` to `%.4f%s` (table at `0x0804C3F0`, by the decimals) and the unit's
  text (table at `0x0804C404`, by the box's unit code), and the text routine draws that
  under the label in white.

In emulation with that RAM the routine goes 492 bytes under its caller's stack pointer,
and it writes no RAM but its stack, the band's buffer and the text buffer at
`0x20008360`.

## On a unit

One retail unit, stock V1.2.0 with the link's code added; the call at `0x08010F0A` goes
to added code that counts and then calls `0x0801CAB0` itself.

| What | Result |
|---|---|
| Calls of `0x08010F0A` in 10.0 s, DC voltage, leads in the air | 60: 5.99 a second |
| Frames of the meter chip in the 20.0 s after it (the link's log of them) | 122: 6.04 a second |
| Automatic, 1.5050 V on the leads (2026-11-30, an image without that code) | a reading on the screen; the three floats NaN |
| Automatic, 1.50 V on the leads (2026-12-12, the owner's photograph) | a reading on the screen; the three labels and no values |
| DC voltage chosen by its key (2026-12-12) | the boxes with values |
| HOLD put on by the blue key, the calls counted before and after (2026-12-12) | one call after the key and none in the 10 s that followed; 34 by a read made 5 s after HOLD was taken off |

The logs are in
[`sessions/2026-12-12_meter_trend`](https://github.com/Metalaria/fnirsi-2c53t-link/tree/main/sessions/2026-12-12_meter_trend)
and
[`sessions/2026-11-30_acv_pairs`](https://github.com/Metalaria/fnirsi-2c53t-link/tree/main/sessions/2026-11-30_acv_pairs).

So with HOLD on the display task does not paint the place: the boxes on the screen are
the ones of the last paint.

## Up and down in the multimeter

Read for the same work: the two keys were to be given a use in the multimeter, where
stock has none for them on its plain screen. The handlers of up (`0x0800A148`) and of
down (`0x0800A900`) go by the mode through a table, and for the multimeter (`0x0800A17A`,
`0x0800A932`) they look at the menu's entry, `ms[0xF2D]`, and at `ms[0xF5D]` (code):

```
0800a17a: ldrb.w r0, [r5, #0xf2d]; ldrb.w r1, [r5, #0xf5d]
0800a182: cmp r0, #5; and.w r0, r1, #0xf0; it eq; cmpeq r0, #0xb0
0800a18c: beq.w 0x800a3ca                 entry 5 and the high four bits at 0xB
0800a190: cmp r0, #0xb0; itt ne; movne r0, #0; strbne.w r0, [r5, #0xf5d]
0800a19a: b.n 0x800a8ca                   out
0800a3ca: ... movw r3, #0x508; strh r3, [0x20002D54] ...   to the queue at [0x20002D74]
```

Down is the same with `0x509` (`0x0800ABA4`).

- With the high four bits of `ms[0xF5D]` not `0xB`, each of the two stores 0 in that byte
  and changes nothing else of the state; with `0xB` there and the menu not on entry 5 it
  changes nothing; with `0xB` there and the menu on entry 5 it gets to the code above.
  (emulation of the two handlers on RAM of the unit, over five pairs of byte and entry
  for the first two cases)
- Twenty-one instructions of the image store `ms[0xF5D]`, these two among them. What
  puts `0xB` in its high bits and what the command `0x508` / `0x509` does were not read.

## PRM's number

On the unit (2026-12-12, DC voltage, leads in the air, PRM on): `REF` at the top left of
the screen and the difference in mV, with 4 decimals under 10 mV (`-1.8000 mV`) and with
3 from there (`-10.700 mV`). In the state, `+0xF3D` is 1, the unit's code `+0xF38` is 0
and the decimals' byte `+0xF34` is 4 or 3 to match.

## Not established

- Why the boxes are empty in Automatic: what fills the three floats was not read.
- What puts `0xB` in the high bits of `ms[0xF5D]`, and what the command of up and down
  with it does.
- The rate in other functions than DC voltage.
