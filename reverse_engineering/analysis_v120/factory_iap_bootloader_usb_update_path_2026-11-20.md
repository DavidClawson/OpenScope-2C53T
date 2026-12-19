# Factory IAP bootloader: how the USB update path actually behaves (entry, power latch, write handling)

**Date:** 2026-11-20
**Source:** static disassembly (capstone, Thumb-2) of
`archive/factory_iap_bootloader_2C53T.bin` (28,672 B, base `0x08000000`,
sha256 `0c9ec7d642d233ea09c87274867ad3460e1dbec37c4332f7edb8f836175630c7`),
plus host-side observations on one retail unit running stock V1.2.0, case
never opened, connected to a Windows host.
**Evidence level:** everything in sections 2, 3 and 5 is read from the code
and has **not** been exercised on hardware. Section 4 is observed, read-only:
nothing was written to the device. No flash, option-byte or protection
register was touched at any point.
**Follow-up (2026-11-23):** the same unit was then updated through this path
three times. Section 8 lists what that confirmed and what it did not.
**Follow-up (2026-12-10):** the bootloader's code and the flash behind the
application were read on the same unit, from inside the application.
Section 9: the code is the archived dump's, and eight pages behind the
application hold FAT directory sectors from an earlier update.
**Why this matters:** the docs describe this path as "MENU + tap Power, a
FAT12 drive named `IAP` appears, drag the `.bin`". That is what the user
sees, but not what the bootloader does, and the gap explains three things
people run into: the tap that is too short, the drive that only appears
after Power is released, and hosts that corrupt the image by writing
anything other than the firmware file.

---

## 1. Summary

1. **MENU is sampled once**, right after reset, with a two-phase matrix scan
   on PE2/PE3. Not pressed: the bootloader jumps to `0x08007000`
   **unconditionally**. There is no vector, checksum or flag check.
2. **The bootloader drives the power-hold pin (PC9) low at start** and only
   drives it high after it has initialised the LCD and drawn
   `Firmware upgrade`. Until then the Power key itself keeps the unit alive.
3. **USB is not started while Power is held.** The bootloader waits for PC8
   to read high (key released) before it initialises USB. PC8 is therefore
   the power-key sense line, active low. It is listed as "Unknown" in
   `HARDWARE_PINOUT.md`.
4. **In upgrade mode, pressing Power again clears PC9**, so the unit switches
   off when the key is released.
5. **Writes are not interpreted as a filesystem.** The handler looks at the
   disk offset only to tell "root directory" from "data area". Every block
   written to the data area is programmed to flash **in arrival order**,
   starting at the target address, whatever file it belongs to.
6. **The only page outside the app slot that an update touches is the flag
   page**, `0x08006800-0x08006FFF`. The calibration half-page
   `0x08006000-0x080067FF` is a separate 2 KB page and no code path in this
   image erases or programs it.
7. **The completion flag `0x41544B38` at `0x08006800` is written but never
   read** by this bootloader.

---

## 2. Entry decision (`main` at `0x08002938`)

Order of the calls that matter:

| Address | What it does |
|---|---|
| `0x08001CD8` | Fills the IAP state struct at `0x20000414` (see section 6). |
| `0x08000934` | PC9 as push-pull output, then **cleared** (`GPIOC+0x14`, mask `0x200`). |
| `0x080004B0` | Scan phase 1: PA7, PB0, PC5, PE2 as inputs with pull; PA8, PC10, PE3 as outputs driven low. |
| `0x08002726` | Reads `GPIOE` (`0x40011800`) mask `0x04`: PE2 low counts as "pressed". |
| `0x080003F8` | Scan phase 2 (only if phase 1 saw the key): PA8, PC10, PE3 as inputs; PA7, PB0, PC5, PE2 as outputs driven low. |
| `0x08002726` | Reads `GPIOE` mask `0x08`: PE3 low confirms. |

Both phases must see the key. If either does not, `main` calls
`0x08002784` with the app address from the state struct (`0x08007000`).
That routine loads SP and PC from the image, disables and resets one
peripheral through CRM, and branches. It does not validate the vector
table, and nothing reads the flag page first.

Two consequences:

- A half-written app slot is jumped into as-is. This matches the
  dark-screen case already described in `docs/dfu_mode_guide.md` (EXP-57),
  where MENU held across a reset was the way back in.
- The key the bootloader looks for connects PE2 and PE3 directly: it is
  seen from both sides. In the matrix documented in `HARDWARE_PINOUT.md`
  ("Button Input"), CH2/Down/Save sit on PE3 against PA7/PC5/PB0 and
  Right/Auto sit on PE2 against PA8/PC10. PE2 x PE3 is the remaining
  crossing of those two groups, which is consistent with it being MENU.
  This is an inference from the scan pattern, not a board trace.

There is no timeout and no second sample. MENU has to be down at the moment
the scan runs, early in `main` and before the LCD is initialised.

---

## 3. Power latch, USB start, exit

After the entry decision, on the upgrade path:

| Address | What it does |
|---|---|
| `0x080006E0` | LCD init. |
| `0x080028CC` | Draws the string `Firmware upgrade`. |
| `0x080029B6` | **PC9 set** (`GPIOC+0x10`, mask `0x200`). First point where the unit holds its own power. |
| `0x080029BC`, `0x080029D2` | Two loops on `GPIOC` mask `0x100`, 10 ms apart: stay here **while PC8 reads low**. |
| `0x080029F8`-`0x08002A0A` | USB device init and connect (core `0x200001C8`, class table `0x200000FC`, descriptor table `0x20000124`). |
| `0x08002A10` | Main loop: status handling (`0x08001D2C`), then if PC8 reads low, **PC9 cleared**. |

Read as a sequence for the user:

1. With the unit off, hold MENU.
2. Press Power **and keep it pressed** until `Firmware upgrade` is on the
   screen. Releasing earlier removes power before the latch is set.
3. Release Power. Only now does the bootloader start USB, so the `IAP`
   drive cannot appear while the key is still down.
4. Pressing Power again switches the unit off.

How long step 2 takes was not measured. It is bounded by the LCD init.

On the app path the bootloader never sets PC9: it leaves it driven low and
relies on the application to raise it, which is what
`HARDWARE_PINOUT.md` already says about PC9 ("first operation in
`main()`").

---

## 4. What a host sees (observed, one V1.2.0 unit; Windows, upgrade-mode USB identity from macOS)

| | Upgrade mode (bootloader) | USB Sharing (application) |
|---|---|---|
| Disk name | `AT32 Msc iap` | `AT32 Disk0` |
| Bus-reported name | `AT32 Mass Storage`, manufacturer `Artery` | `AT32 Mass Storage` |
| USB ID | `2e3c:5720`, version 2.00: the same as USB Sharing | `VID_2E3C&PID_5720`, `REV_0200` |
| Disk size | 8,386,560 B | 14,680,064 B |
| Logical sector size | 2048 B | 4096 B |
| Volume | FAT, label `IAP`, 8,347,648 B, 8,339,456 B free | FAT, no label, 14,643,200 B |
| Contents | `Ready.TXT`, 0 bytes | `LOGO`, `Screenshot file`, `Screenshot simple file`, ... |

Notes:

- 8,386,560 / 2048 = 4095 sectors. The archived image carries the strings
  `Msc iap`, `IAP` and `Ready`/`TXT`, and a 4095-sector total shows up in
  its (compressed) initialised data. The archived unit-1 dump and this unit
  agree on everything that could be compared from the host.
- The application's drive reports **4096-byte** logical sectors on this
  unit, and 14,680,064 / 4096 = 3584 blocks. That is what the V1.2.0
  READ CAPACITY handler returns for LUN 0 (`0x080303D2`): block size
  4096, and 3584 blocks when `DAT_20001066` is 0 or 512 blocks otherwise.
  The 512 that `stock_iap_bootloader.md` listed as the block size is that
  second block count. Corrected there in this PR.
- The application's drive exists only while the full-screen "USB Sharing"
  image is shown. With USB Sharing off, the host sees no device at all.
- On this unit, "MENU + tap Power" with the cable attached did not reach
  upgrade mode. The sequence in section 3, started with the cable
  unplugged and plugging it in after releasing Power, did. Which of the two
  differences mattered (the length of the press or the cable) was not
  isolated.
- A managed Windows laptop refused the copy with "Access denied" although
  the volume was not read-only: Defender Device Control was enabled. Worth
  knowing before blaming the device.

---

## 5. How writes are consumed (static)

### 5.1 Dispatch by disk offset (`0x080020B0`)

The MSC write callback receives the byte offset on the virtual disk:

| Offset | Sector (2048 B) | Action |
|---|---|---|
| `0x0000`, `0x3000`, `0x3800` | 0, 6, 7 | Ignored (boot sector, the two FAT copies). |
| `0x4000` | 8 | Root directory: `0x08001C0C`. |
| anything else below `0x8800` | 1-5, 9-16 | Ignored. |
| `>= 0x8800` | 17 and up | Data area: `0x08001ED8`. |

The FAT is never consulted. The bootloader does not know which cluster
belongs to which file.

### 5.2 Root directory writes (`0x08001C0C`)

Starting at the third 32-byte entry, it looks for an entry whose attribute
byte is exactly `0x20` and whose **next** slot has attribute `0x00`, i.e.
the last plain file in the directory. That raw entry is copied to
`0x200003F4` (name at `+0`, extension at `+8`, size at `+0x1C`). If none is
found the copy is zeroed.

Every time such an entry is found, **the running offset is reset to 0**.

### 5.3 Data-area writes (`0x08001ED8`)

1. The first two words of the first data block seen are remembered
   (`0x20000080`, `0x20000084`) until a programming run succeeds.
2. The block is taken as firmware if the remembered extension is `BIN` or
   `bin`. Failing that, it is still taken as firmware if the two remembered
   words look like a vector table: `(w0 & 0xF0000000) == 0x20000000` and
   `(w1 & 0xFF000000) == 0x08000000`.
3. Otherwise, if the remembered name starts with `JUMP`, status becomes 7
   (jump to the app after about a second, nothing programmed). Anything
   else is dropped.
4. If the remembered size is 0 (data arrived before a directory entry with
   a size), the size is assumed to be the whole app slot and a "size
   pending" byte (`0x2000007C`) is set. The next root-directory write that
   brings a size closes the run if enough data has already been programmed.
5. On the first block of a run: the target address is chosen (5.4), the
   flag page is erased (5.5), status becomes 1.
6. If the size exceeds the app slot: status 4 (`Large`).
7. The block is programmed at `target + running offset` by `0x08002478`
   (page-erases as it goes when the address is page-aligned, upper bound
   checked against the end of flash), and the running offset advances by
   the block length. **The disk offset of the block is not used.**
8. When the running offset reaches the size: status 2, flag written.
   On a programming error: status 3.

Once status is 2 or 6, further data is ignored until the next power cycle.

So the bootloader treats the data area as a **stream**. It gets the right
image only if the host writes the firmware file's clusters in file order
and writes nothing else to the data area during the run. This is the
mechanism behind the existing warning about Finder: an AppleDouble `._`
file, a `.DS_Store` or an index file written to the data area while the
remembered extension is `BIN` is programmed into the app slot like any
other block, and a directory rewrite in the middle of the run restarts the
stream at offset 0.

### 5.4 Target address from the file name (`0x08001B74`)

If the 8.3 name starts with `A` followed by six hex digits, those digits
are taken as an offset from `0x08000000`, accepted only when
`0x7000 <= offset <= flash size`. The image is then programmed there and
the post-update jump goes there. Any other name gives the default
`0x08007000`.

`APP_2C53T_...bin` (short name `APP_2C~1.BIN`) and `openscope-...bin` fail
the hex test at the second character, so they take the default. The check
keeps this feature out of the bootloader and the calibration page. It is
still worth avoiding image names of the form `A0nnnnn.bin`.

### 5.5 Flag page

- Start of a run (`0x08001CB8`): erase the page at `app - page size` =
  `0x08006800`.
- Successful end (`0x0800208C`): program `0x41544B38` at `0x08006800`.
- Nothing in this image reads that word. The archived dump has it set
  (`38 4B 54 41` at file offset `0x6800`).

Page size is 2048 B when the flash-size register (`0x1FFFF7E0`) reads 256
or more, 1024 B otherwise. On this part that puts calibration
(`0x08006000-0x080067FF`) and the flag (`0x08006800-0x08006FFF`) in
different pages.

### 5.6 Status (`0x08001D2C`)

The status file is renamed to report progress. The name table is at
`0x08001DF4`.

| Status | File name | What follows |
|---|---|---|
| 0 | `Ready` | Waiting. |
| 1 | (unchanged) | Programming. |
| 2 | `Success` | USB re-enumerates, about 1 s later the bootloader jumps to the target. |
| 3 | `Failed` | USB re-enumerates. No jump. |
| 4 | `Large` | USB re-enumerates. No jump. |
| 5 | `Unkown` (sic) | No code path that sets it was found in the write handler. |
| 6 | (unchanged) | Idle after 2, 3 or 4. |
| 7 | `Jump` | About 1 s later the bootloader jumps to the target. |

---

## 6. IAP state struct (`0x20000414`)

| Offset | Meaning | Value on this part |
|---|---|---|
| `+0x00` | Flash base | `0x08000000` |
| `+0x04` | App address | `0x08007000` |
| `+0x08` | Flash size | flash-size register x 1024 |
| `+0x0C` | Max app size | flash size - `0x7000` |
| `+0x10` | Page size | `0x800` |
| `+0x14` | Page mask | `0x7FF` |
| `+0x24` | Target of the current run | `0x08007000` unless 5.4 applies |
| `+0x28` | Running offset | |
| `+0x2C` | Status | see 5.6 |

---

## 7. Not verified, open questions

- Nothing in sections 2, 3 and 5 was run on a device. In particular the
  `JUMP` file, the name-addressed target and the vector-table fallback are
  code readings only.
- Whether a short tap fails because of the power latch (section 3) or for
  another reason was not measured. A scope on PC9 during a MENU + Power
  start would settle it.
- What the unit does when Power is pressed with the charger already
  attached was not looked at. It may not be a cold start of the MCU, in
  which case the one-shot MENU sample in section 2 would not run.
- PC8 is identified from the bootloader only. The V1.2.0 application also
  tests `GPIOC` input bit 8 (for example at `0x0802B3BA`, image base
  `0x08007000`), but what it does with it was not analysed.
- MENU = PE2 x PE3 is an inference (section 2).
- The comparison in section 4 cannot tell whether the bootloader on a
  V1.2.0 retail unit is byte-identical to the archived unit-1 dump. Flash
  access protection prevents reading it out, and no attempt was made.
  **Answered on 2026-12-10 for this unit's code, read from inside the
  application: section 9.1.**

---

## 8. Follow-up on hardware (2026-11-23)

Same retail unit (stock V1.2.0, case never opened). Host: macOS 13.7.8 on an
Intel MacBook Pro, `scripts/iap_flash.py` at commit `7480998`. Three updates
through the factory IAP drive, one after the other:

1. the unmodified stock image `APP_2C53T_V1.2.0_251015.bin`;
2. and 3. two images derived from it: stock with 10 bytes changed and about
   2.4 KB appended (753,776 B), built by
   [stock-link](https://github.com/Metalaria/fnirsi-2c53t-link). That patch
   adds a vendor HID interface to the running stock application with a
   read-only memory request, which is what made the read-backs below possible
   without touching the access protection.

All three updates completed and the unit booted each time.

| Claim in this note | What the unit showed | Status |
|---|---|---|
| Section 3: hold MENU, hold Power until the text, release, then USB appears | Used four times (once read-only, three updates), cable plugged in after releasing Power. It entered upgrade mode every time. | Works on this unit. The short tap was not retried, so which difference mattered is still not isolated. |
| Section 4: upgrade-mode identity | `2e3c:5720`, version 2.00, product `AT32 Mass Storage`, manufacturer `Artery`, medium `Msc iap`, 8,386,560 B | Captured (was missing). Same VID:PID as the application's USB Sharing drive. |
| Section 5: data-area writes are programmed in arrival order | `iap_flash.py` on macOS writes the changed 2048-byte sectors in ascending order, one sector per write: the FAT, the directory, then the file's data. After updates 2 and 3 the application area read back **byte-identical** to the image file (753,776 B each). | Consistent with the model. Not a proof of it: a writer that sends sectors in order cannot tell arrival order from disk offset. |
| Section 5.5: `0x41544B38` is programmed at `0x08006800` on success | The page reads `38 4B 54 41` followed by `FF` | Confirmed. |
| Summary item 6: an update does not touch `0x08006000-0x080067FF` | After the three updates the page is not erased: 345 bytes of the 4 KB at `0x08006000` are not `FF`, and the first byte is `0x55` as in the archived dump. | Consistent. There is no copy from before the first update (stock gives no way to read it), so this is not a before/after comparison. |

Still open, unchanged: PC9 timing during a MENU + Power start, the `JUMP`
file, the name-addressed target and the vector-table fallback.

---

## 9. Follow-up on hardware (2026-12-10)

Same retail unit. It now runs stock V1.2.0 with the HID link of
[Metalaria/fnirsi-2c53t-link](https://github.com/Metalaria/fnirsi-2c53t-link)
patched in: an application image of 759,100 B that ends at `0x080C053C`.
The link has a request that reads MCU flash and SRAM. It is served by code
inside the application, so the read-out protection that stops a debugger
does not come into it. Everything below was read with it and nothing was
written. Each hex dump went through a pipe into a few lines of Python that
printed counts, and was not kept. What they printed, and the commands, are
in [`sessions/2026-12-10_flash_map`](https://github.com/Metalaria/fnirsi-2c53t-link/tree/main/sessions/2026-12-10_flash_map).

### 9.1 The bootloader's code is the archived dump's

| Read | Result |
|---|---|
| `0x08000000-0x08005FFF`, twelve pages of 2048 B | The SHA-256 of each page equals that of the same page of `archive/factory_iap_bootloader_2C53T.bin`. The first 48 bits of each hash were compared. |

In the archived dump the last byte below `0x08006000` that is not `FF` is at
`0x08005873`. The two pages after that, `0x08006000` (settings) and
`0x08006800` (the flag of 5.5), are each unit's own and were not compared;
the sha256 at the top of this note covers them too, so it is not the figure
to compare a unit against.

So what sections 2, 3 and 5 read in the dump is the code this retail unit
runs. Nothing more of those sections was exercised than section 8 lists.

### 9.2 What is in the application slot behind the image

| Read | Result |
|---|---|
| `0x080C0000-0x080FFFFF`, 128 pages | One run of pages with bytes that are not `FF`: `0x080C0000-0x080C47FF`, nine pages. The first holds the end of the current image. The 119 pages after the run are all `FF`. |
| `0x080C0800-0x080C47FF`, the eight pages after the image's last | 16,162 of 16,384 bytes are not `FF`; 14,864 are zero; 1,063 are printable ASCII. The last byte that is not `FF` is `0x080C47FF`, the last of a page. |
| The same eight pages, as aligned 32-bit words | None is an address in `0x08007000-0x080CFFFF` or in `0x20000000-0x20037FFF`. |
| The same eight pages, page by page | Three are all zeros. The other five start with `2e 20 20 20 20 20 20 20 20 20 20 10`: the entry `.` of a FAT directory, attribute `0x10`. |
| Runs of eight or more printable characters in them | 32. The first twelve were printed: `.`, `..` and ten 8.3 short names of the kind `COMxxx~1.yyy`, short forms of folders named after Android application packages. They are the owner's tablet's and are not reproduced. |

Those eight pages are not firmware. They are sectors of a FAT volume's data
area, directories of the kind Android creates on a volume it mounts, and
they sit in MCU flash at the addresses that follow an application image.

What is known about how they got there:

- The owner's first update of this unit, more than a year before, was done
  from an Android tablet. Which firmware version that was is not known,
  and the update was not observed.
- The three updates of section 8 and every later one were written with
  `scripts/iap_flash.py`, directory entry first, then the file's data.
- The arithmetic fits a stream that went on past the firmware file. The
  V1.2.0 image is 751,232 B, 367 sectors of 2048 B, which end at
  `0x080BE800`. From there to `0x080C47FF` there are exactly twelve more
  sectors; `0x08007000-0x080C47FF` is 379 sectors. The later images, of up
  to 759,100 B, have rewritten the first four of the twelve.

That is what 5.3 describes: blocks of the data area programmed in arrival
order, whatever file they belong to, until a size closes the run. Step 4
(data first, the size taken as the whole slot until a root-directory write
brings one) is the path that fits a host that writes the file's data, then
its own directories, then the entry's size. It is a fit, not a trace: no
update from Android was repeated or captured.

### 9.3 What it does and does not affect

- Stock V1.2.0 did not read those pages. Its start-up table at
  `0x080BE314` has two entries: `0x080BE480`, decompressed to `0x20000000`
  by the routine at `0x080071C0`, which is inside the image; and
  `0x080BE680`, the end of the image, with the routine at `0x0800721C`,
  which stores zeros over `0x20001240` and reads nothing. Five other
  aligned words of the image have a value past its end; each decodes as one
  instruction that writes `r8` (a `movt`, four `add.w`), not as a literal.
- None of the updates of section 8 or later wrote those pages: the
  longest image, 759,100 B, ends before them. The unit has run stock
  V1.2.0 and the patched images with them there.
- By the code, an update erases only the pages it programs (5.3, step 7):
  a longer image erases them as it reaches them, a shorter one leaves them.
- A full-chip comparison of a unit's application slot against a release
  file will differ past the end of the file on a unit updated this way.

Not done: reading the flash-size register (`0x1FFFF7E0`), which the link
does not serve, so section 6's largest application, the flash size less
`0x7000` (1,019,904 B if the register reads 1024), was not confirmed by a
read; and no image longer than 759,100 B has been written to the unit.

---

## 10. Follow-up on hardware (2026-12-11 and 2026-12-12)

Same retail unit. The two things 9.3 left as not done.

| What | Result |
|---|---|
| The flash-size register, `0x1FFFF7E0` (2026-12-11). The link's code in the application now reads it and reports it. | `0x0400`: 1024 KB. Section 6's largest application is then 1,019,904 B on this unit. |
| An update with an image of 760,716 B, which ends at `0x080C0B8C` (2026-12-12, `scripts/iap_flash.py` on macOS) | The tool ended with `Firmware flashed` and the unit started. The application area read back over the link, 760,716 B, equal to the image file. |
| A second one, 760,740 B, ending at `0x080C0BA4` (the same day) | The same: flashed, started, 760,740 B read back equal to the image file. |
| The calibration table in the settings page (`0x08006038`-`0x0800612F`), read before and after each of the two | Identical. |

These are the first two images on this unit that go past `0x080C07FF`: their last
sector is in the page at `0x080C0800`, the first of the eight pages of 9.2 that
held sectors of a FAT volume. So that page has been written by an update, and the
part of the image in it reads back as the image.

Not read after these updates: the rest of that page past the end of the image,
and the seven pages after it. So "a longer image erases them as it reaches
them" (9.3) is still the code's reading for the bytes past the image, not a
read-out. The logs are in
[`sessions/2026-12-12_meter_trend`](https://github.com/Metalaria/fnirsi-2c53t-link/tree/main/sessions/2026-12-12_meter_trend)
and in
[`docs/hardware_results_2026-12-11.md`](https://github.com/Metalaria/fnirsi-2c53t-link/blob/main/docs/hardware_results_2026-12-11.md).
