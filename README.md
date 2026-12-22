# OpenScope 2C53T

**Open-source firmware for the FNIRSI 2C53T, a $76 handheld oscilloscope, multimeter and signal generator.**

| Scope | Spectrum | Multimeter |
|---|---|---|
| ![Two live channels with measurements and softkeys](docs/screenshots/readme-scope.png) | ![FFT of the live signal](docs/screenshots/readme-fft.png) | ![Multimeter with softkeys](docs/screenshots/readme-meter.png) |

<p align="center">
  <b><a href="#getting-started">Install</a></b> ·
  <b><a href="docs/status.md">What works</a></b> ·
  <b><a href="docs/button_manual.md">Manual</a></b> ·
  <b><a href="docs/building.md">Build</a></b> ·
  <b><a href="docs/fpga_guide.md">FPGA</a></b> ·
  <b><a href="docs/devlog/README.md">Devlog</a></b> ·
  <b><a href="https://github.com/DavidClawson/OpenScope-2C53T/discussions">Discussions</a></b>
</p>

> [!WARNING]
> **For the 2C53T only.** Don't flash it to a 2C23T, a 2C53P or any other model ([why, and what to use instead](docs/install.md)).
>
> **Back up your factory calibration first.** Flashing overwrites it, and it can't be recovered afterwards ([how](docs/install.md#back-up-your-factory-calibration-first)).
>
> **This is development firmware.** Don't rely on its readings for anything that matters.

## What it does

**Oscilloscope**
- Two live channels with AUTO, NORMAL and SINGLE triggering, edge, level and position
- Live measurements for both channels under the trace, plus cursors
- FFT, waterfall and X-Y views of the live signal
- Pass/fail masks that learn from good captures and stop on a bad one

**Multimeter**
- Volts, amps, resistance, continuity and diode, with Hold and Relative
- Big, Limits, Graph, Stats and Fuse views

**Everywhere**
- Keys labelled on screen with what they do
- Four color themes, and settings that survive a power cycle
- Installs over USB with the case closed

**Not there yet:** math channels, protocol decoders, the Bode plot and saving screenshots on the device. The signal generator works, but its output has only been checked with the scope itself. [The status page](docs/status.md) says how far each feature has been tested.

## New

**Our own FPGA design.** We wrote a replacement for the design FNIRSI loads into the scope's FPGA. It's experimental and a separate build, and it can do things the original can't. [How it works, how to try it, and ideas to pick up](docs/fpga_guide.md).

*Peak detect* catches pulses shorter than the sample rate. Both halves show the same signal:

<p align="center">
  <img src="docs/screenshots/scope-peak-detect.gif" width="480" alt="Ten captures of the same signal: pulses mostly missing, then all visible">
</p>

*Averaging* pulls small signals out of the noise. This is the same 100 mV sine, without and with it:

| Normal | Average |
|---|---|
| ![A ragged staircase](docs/screenshots/scope-average-off.png) | ![A smooth sine](docs/screenshots/scope-average-on.png) |

You can also *move the trigger* along the time axis, to see more of what came before it or wait for what comes long after.

**A bigger trace, when you want it.** The softkey bar can hide until you press a key. One user asked for it, and it's a setting you can turn on ([v0.6.0-rc2](https://github.com/DavidClawson/OpenScope-2C53T/releases/tag/v0.6.0-rc2), a pre-release; [tell us how it feels](https://github.com/DavidClawson/OpenScope-2C53T/issues/146)).

<p align="center">
  <img src="docs/screenshots/scope-softkeys-autohide.gif" width="320" alt="The softkey bar appearing over a full-height trace, then going away">
</p>

**Also recent**
- **A faster screen with softkey menus.** Opening a menu went from 444 ms to 61 ms ([v0.6.0-rc1](https://github.com/DavidClawson/OpenScope-2C53T/releases/tag/v0.6.0-rc1), a pre-release).
- **A meter checked against a reference.** DC volts, AC volts and resistance agree within 0.35% on one unit ([v0.5.0](https://github.com/DavidClawson/OpenScope-2C53T/releases/tag/v0.5.0)).

Every step, wrong turns included, is in the [devlog](docs/devlog/README.md).

## Getting started

<a id="first-time-hardware-setup"></a>

1. **[Back up your factory calibration](docs/install.md#back-up-your-factory-calibration-first).** You do this once, and it can't be done later.
2. **[Download a release](https://github.com/DavidClawson/OpenScope-2C53T/releases).** `coldtrace` starts in the scope, and its meter reads DC volts only. `coldtrace-meter` starts in the meter with every function.
3. **Start upgrade mode.** Unplug USB, hold **MENU** and tap **Power**, then plug USB in. A drive named `IAP` appears.
4. **Copy the firmware over.**
   - Windows: drag the `.bin` onto the `IAP` drive.
   - macOS and Linux: run `python3 scripts/iap_flash.py flash <file.bin>`. Don't drag it in Finder, which corrupts the write.

FNIRSI's bootloader stays in place, so you can put the original firmware back the same way. The [install guide](docs/install.md) has the details and the recovery steps.

To build it yourself, see [Building OpenScope](docs/building.md). To try the interface without a scope, open the [simulator in your browser](https://davidclawson.github.io/OpenScope-2C53T/sim/). You can also use it to [translate the screens](translations/README.md). There's a fuller [emulator](emulator/README.md) for development.

## Help wanted

You don't need to write code.

- **Run it on your scope and tell us what happens.** Most of it has been tested on only one or two.
- **[Say how the new scope menus feel](https://github.com/DavidClawson/OpenScope-2C53T/issues/146).**
- **[Suggest what the FPGA should do next](https://github.com/DavidClawson/OpenScope-2C53T/discussions/150).**

[More ways to help](docs/help_wanted.md) covers measurements, board photos, translations and open puzzles. To send code, start with [CONTRIBUTING.md](CONTRIBUTING.md).

## How it works

| | |
|---|---|
| [Architecture](reverse_engineering/ARCHITECTURE.md) | How the hardware fits together. Start here |
| [The FPGA guide](docs/fpga_guide.md) | What the FPGA does and how to change it |
| [Pinout](reverse_engineering/HARDWARE_PINOUT.md) | Every processor pin |
| [FPGA protocol](reverse_engineering/FPGA_PROTOCOL_COMPLETE.md) | Commands and data between processor and FPGA |
| [Stock bitstream](reverse_engineering/fpga-bitstream/README.md) | FNIRSI's FPGA design, decoded |
| [Board revisions](docs/board_revisions.md) | The two known boards and their parts |
| [All documentation](docs/README.md) | The full index |

<a id="hardware"></a>
<details>
<summary><b>Hardware at a glance</b></summary>

| Part | Details |
|---|---|
| Processor | Artery AT32F403A, Cortex-M4F at 240 MHz, 1 MB flash, 224 KB RAM |
| FPGA | Gowin GW1N-UV2, 2304 LUTs |
| Scope converter | AD9288, two 8-bit channels |
| Display | ST7789V, 320×240 |
| Storage | Winbond W25Q128, 16 MB |
| Signal generator | The processor's 12-bit DAC |
| Keys | 15 buttons |

The processor's markings are sanded off. We identified it by probing its registers.

</details>

<a id="reverse-engineering"></a>
The original firmware was reverse-engineered from its binary, and this one is written from scratch. The repository contains none of FNIRSI's source code ([method and legal basis](reverse_engineering/README.md)).

## Thanks

[@maksidze](https://github.com/maksidze) and [@Stlkv](https://github.com/Stlkv) cracked the FPGA's startup, the problem that blocked this project for four months ([the story](docs/devlog/2026-08-13-cold-boot-to-scope.md)). Many others have sent measurements, board photos, fixes and features.

Related projects: [OpenScope-2C23T](https://github.com/rosenrot00/OpenScope-2C23T) for the 2C23T, [FNIRSI_1013D_Firmware](https://github.com/pecostm32/FNIRSI_1013D_Firmware) and [Fnirsi1013D](https://github.com/Atlan4/Fnirsi1013D) for the 1013D, [1013D/1014D hardware notes](https://github.com/pecostm32/FNIRSI-1013D-1014D-Hack), and [radpro](https://github.com/Gissio/radpro) for Geiger counters.

## License

[GPL v3](LICENSE)
