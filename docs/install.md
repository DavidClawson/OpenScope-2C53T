# Installing OpenScope

> ### 🛑 This firmware is for the FNIRSI **2C53T** only
>
> **Do not flash it to a 2C23T, a 2C53P, or any other FNIRSI model.** The boards are close relatives but not interchangeable: different pin assignments, different FPGA transport, different application base address, and a different factory bootloader. Flashing this to the wrong model will not work and, if you follow Path B of [First-Time Hardware Setup](#first-time-hardware-setup), it will overwrite that device's factory bootloader with one built for the 2C53T. (Path A, the `guest` images, leaves the bootloader alone, but is still built for the 2C53T's hardware and not for any other model.)
>
> - **FNIRSI 2C23T** → use [rosenrot00/OpenScope-2C23T](https://github.com/rosenrot00/OpenScope-2C23T), which is written for that hardware.
> - **Anything else** → there is no open firmware for it yet. Please don't experiment with this one.
>
> Check the model printed on the back of your unit before you start. If you have already flashed the wrong device, open an issue — the AT32's ROM DFU mode is unerasable mask ROM, so recovery is almost always possible.

## Back up your factory calibration first

Do this once per unit, before the first OpenScope flash. It cannot be done afterwards.

Each 2C53T carries its own calibration in one 4 KB page of MCU flash, `0x08006000`–`0x08006FFF`. The values are per unit: 127 of the 256 calibration bytes differ between a pristine V1.4 unit and bench unit #1, and the three units compared in [`archive/factory_cal/`](../archive/factory_cal/README.md) differ pairwise across the whole block ([#28](https://github.com/DavidClawson/OpenScope-2C53T/issues/28)). No firmware we hold computes the values, so a page that is lost has nothing to be restored from. The v0.4.0 release notes state that OpenScope images overwrite it.

You need the page as a 4096-byte file. Photos of the screen can't be written back; the file can, byte for byte, with the ROM DFU command below.

Steps, before you flash anything else:

1. Put the unit in upgrade mode:
   1. Disconnect the USB cable.
   2. Hold **MENU** and tap **Power**.
   3. Connect the USB cable. The unit shows a drive named `IAP`.
2. Flash the `caldump` image from a release newer than v0.6.0-rc2 (`python3 scripts/iap_flash.py flash <path>`, or drag it onto the `IAP` drive on Windows). It only reads: it contains no code that can erase or write flash.
3. The unit restarts into it and shows the page's CRC32. Leave the USB cable in and save the page:

   ```bash
   pip install pyserial                 # one-time
   python3 scripts/cal_usb_backup.py    # saves 2c53t-calibration-<unit>-<crc>.bin here
   ```

   The script reads the page twice and saves it only if both reads match each other and the device's own CRC32. Check that the CRC32 it prints is the one on the screen, then keep a second copy of the file somewhere else. If it says `SUSPECT` or `No backup made`, stop and open an issue before you flash anything else.

   The `caldump` images up to v0.6.0-rc2 have no USB. They only show the page on the screen, so flash a newer one to get a file.
4. Flash the scope image. The caldump image doesn't read the buttons, so **Power** does not turn it off. To get from caldump to upgrade mode:
   1. Disconnect the USB cable.
   2. Push the pinhole reset. On battery this turns the unit off, and the screen goes dark.
   3. Hold **MENU** and tap **Power**. The LCD shows "Firmware upgrade". **Power** without **MENU** starts caldump again.
   4. Connect the USB cable. The unit shows a drive named `IAP`.

   If that doesn't work, leave the USB cable connected, hold **MENU**, push the pinhole reset, and hold **MENU** for a few seconds more.

To put your own page back later, enter ROM DFU (open case, BOOT0 + pinhole reset; see the [DFU Mode Guide](dfu_mode_guide.md)) and run:

```bash
dfu-util -a 0 -d 2e3c:df11 -s 0x08006000 -D <your-caldump.bin>
```

where `<your-caldump.bin>` is the file from step 3. The archived factory bootloader used by the DFU guide's recovery recipe stops at `0x08005FFF` and no longer touches this page; until [#38](https://github.com/DavidClawson/OpenScope-2C53T/issues/38) it was 28,672 bytes and wrote unit #1's page over yours, so if you ran that recipe before, run this command.

## Restoring Stock or Flashing via USB-C (macOS & Linux)

The device's **stock bootloader** also accepts firmware over USB-C — handy for restoring the original FNIRSI firmware or flashing without the HID bootloader. To put the device in upgrade mode:

1. Disconnect the USB cable.
2. Hold **MENU** and tap **Power**. The LCD shows "firmware upgrade".
3. Connect the USB cable. The device shows a FAT12 volume named `IAP`.

If you connect the USB cable before you tap **Power**, the device does not start upgrade mode.

> **macOS users:** do **not** drag-drop the `.bin` in Finder — macOS's FAT driver corrupts the write (the volume uses 2048-byte sectors and Finder adds AppleDouble `._` junk the bootloader misreads as firmware). Use the bundled flasher, which writes the device correctly:

```bash
brew install mtools                  # one-time (Linux: sudo apt install mtools)
python3 scripts/iap_flash.py         # detect device → pick firmware → flash
```

It auto-detects the device and available images, verifies the stock firmware by SHA-256, and shows a progress bar. Subcommands: `status`, `list`, `flash <path>`, `doctor` (prerequisite check), `guide` (full walkthrough). A bad flash is never a brick — re-enter upgrade mode and reflash any image.

**Windows** users can skip the tool — drag-drop the `.bin` onto the `IAP` drive (the official FNIRSI method; Windows' FAT driver handles the volume cleanly).

If the factory bootloader itself is gone (MENU + Power no longer mounts `IAP`), the way back is the [full factory restore](dfu_mode_guide.md#full-factory-restore-recover-menupower-upgrade-mode). If you ran it before [#38](https://github.com/DavidClawson/OpenScope-2C53T/issues/38), when the archive was 28,672 bytes, it wrote unit #1's calibration over yours: put your own page back with its step 3.

## First-Time Hardware Setup

There are two ways in. They differ in whether you open the case and in what happens to the factory bootloader at `0x08000000`. Back up your calibration first either way ([above](#back-up-your-factory-calibration-first)).

### Path A: a guest image through the factory IAP (default; case closed; nothing erased)

`make guest-coldtrace` and the release's `*-coldtrace.bin` link at `0x08007000` and run under FNIRSI's own bootloader. Disconnect the USB cable. Hold **MENU** and tap **Power**. Then connect the USB cable. The unit shows the `IAP` drive, and `scripts/iap_flash.py` writes the image ([Restoring Stock or Flashing via USB-C](#restoring-stock-or-flashing-via-usb-c-macos--linux)). The factory bootloader is never touched, so MENU + Power keeps working, and no step on this path can wipe it.

**You do not need ROM DFU if the unit has ever run FNIRSI's firmware.** The stock app sets EOPB0 = `0xFE` (224 KB SRAM) itself on its first boot (disassembly: [`stock_iap_bootloader.md`](../reverse_engineering/analysis_v120/stock_iap_bootloader.md) §5A, guard at `0x1FFFF810`), and it cannot run in 96 KB mode: its initial stack pointer is `0x20036F90`. A unit that has ever booted stock therefore already has the byte. Checked on a pristine V1.4 (unit #3): the v0.4.0 `caldump` and `coldtrace` images booted through the IAP drive with no DFU step.

To check your unit, flash the guest image. If it comes up, the unit is in 224 KB mode and you are done. A 96 KB unit should not get that far (not observed): the guest images put the stack at `0x20037FE0`, above the 96 KB ceiling at `0x20018000`. On builds where the shell enumerates, `version` prints `SRAM: 224KB (EOPB0=0xFE)`. Be aware that this line is a fixed string in the firmware (`firmware/src/drivers/usb_debug.c`), not a read of the option byte, so it tells you the image is running and nothing more.

ROM DFU is needed only for a unit that has never booted FNIRSI's firmware and still has the 96 KB default. If it still has the stock image, power it up into stock once and let it reach the scope screen. The disassembly says the stock app sets the byte on that boot; this has not been observed on a unit that was in 96 KB mode. If there is no stock image to boot, step 5 of Path B is the fix, with the warning that goes with it. Note that the `caldump` image is a guest image too and will not run on such a unit either, so the calibration backup above is not possible there and there is no verified way to take it. Ask in an issue before step 5.

Use the `IAP` drive for the first flash. The USB-staged `fwapply` installer is safe **from v0.4.1 on** (#45: it can no longer call into flash, and `scripts/test_ramfunc_isolated.py --check-bin` proves it per image; a staged install completed on unit #1 on 2026-10-05). The **v0.4.0** build of that installer hangs ([#42](https://github.com/DavidClawson/OpenScope-2C53T/issues/42), EXP-57/EXP-59): never `fwapply` *from* a unit running v0.4.0.

### Path B: OpenScope's HID bootloader through ROM DFU (case open)

Choose this only if you want our USB HID bootloader (`make flash`, Settings → Firmware Update) in place of FNIRSI's. It needs the case open and the AT32's **ROM DFU mode**, and `make flash-all` replaces the factory bootloader. After the first flash, all later updates go over USB-C with the case closed.

> **The option-byte write (step 5 below) is the dangerous step.** The blob also writes FAP = `0xA5`, i.e. read protection off (layout comment above `option_bytes48.bin` in `firmware/Makefile`), which is more than the SRAM size. Changing read protection is the operation on this MCU that can erase internal flash wholesale, and a failed option-byte write (`SET_ADDRESS not correctly executed`) leads to the `:unprotect:force` recovery in the [DFU guide's troubleshooting](dfu_mode_guide.md#troubleshooting), which does erase all of it: factory IAP bootloader and calibration page included. Back up the calibration first. Path B with step 5 skipped, on a unit that already has the 224 KB byte, has not been tested, so do not assume `make flash-all` works without it.

> **Two bootloaders — don't confuse them.** *ROM DFU* (entered via BOOT0 + pinhole reset, LCD dark, `2e3c:df11`) is the only mode that can write option bytes. You need it for Path B, and for the one-time EOPB0 setup on a unit that has never run stock. The *USB HID bootloader* (Settings → Firmware Update, or POWER+PRM during reset, "BOOTLOADER MODE" on the LCD) handles every update after that but cannot write option bytes.

**See the full walkthrough with photos: [DFU Mode Guide](dfu_mode_guide.md)**

> **Windows users:** community member [@baraa1936](https://github.com/baraa1936) wrote a screenshot-by-screenshot walkthrough for flashing from Windows using the Artery ISP GUI tool (including the EOPB0 / 224KB SRAM option-byte step) — see [issue #20](https://github.com/DavidClawson/OpenScope-2C53T/issues/20).

The short version:

1. Open the case (6 Phillips screws on back)
2. Use a jumper wire to bridge 3.3V (from the SWD header near USB-C) to the BOOT0 pull-down resistor (MCU side, near the main chip)
3. While holding 3.3V on BOOT0, press the pinhole reset button, then release both
4. Verify ROM DFU: `dfu-util -l` should list `2e3c:df11` with alt interfaces 0 (Internal Flash) and 1 (Option Byte)
> **⚠ Step 6 is the irreversible-feeling one.** `make flash-all` writes our bootloader over flash address `0x08000000`, replacing the FNIRSI factory IAP bootloader. Before you run it, confirm one last time that the device is a **2C53T** — this is the step that removes a wrong-model device's way back. Everything before it is recoverable by simply not continuing. If you want to keep the stock bootloader entirely, use Path A, the [MENU + Power channel](#restoring-stock-or-flashing-via-usb-c-macos--linux) with a `guest` build, which never touches `0x08000000`.

5. Set EOPB0 = 0xFE → 224KB SRAM mode (one-time; the byte is already set on a unit that has run stock, but skipping this step is untested, and it also writes FAP — see the warning above):
   ```bash
   cd firmware
   dfu-util -a 1 -d 2e3c:df11 -s 0x1FFFF800 -D build/option_bytes48.bin
   ```
   Expect `Download done. / File downloaded successfully`. The `Invalid DFU suffix signature` and `Error sending dfu abort request` warnings are cosmetic.
6. Pinhole reset to stay in DFU, then flash the bootloader and application:
   ```bash
   make flash-all
   ```
   If the application write finishes but the device does not come up running the
   app, do not assume it booted. Remove the BOOT0 jumper, reset into the USB HID
   bootloader, and run `make flash` to install the application through the
   bootloader.
7. Remove the BOOT0 jumper, pinhole reset, close the case — you won't need to open it again once the application boots

## Normal Development Cycle (case closed)

Once the USB HID bootloader is installed, updates are simple:

1. On the device: **Settings > Firmware Update** (shows "BOOTLOADER MODE" screen)
2. On your computer:
   ```bash
   cd firmware && make flash
   ```
3. The device auto-reboots into the updated firmware

If the app image is invalid or will not boot, reset while holding **POWER+PRM**
to force the HID bootloader. POWER alone remains the normal battery power-on
gesture.
