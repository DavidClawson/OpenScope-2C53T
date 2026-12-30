# The scope's FPGA: a guide

The FNIRSI 2C53T has a small FPGA between its converters and its processor. We
took its bitstream apart, learned how the board is wired, and wrote a
replacement with open-source tools. This page explains what we know, so you can
change it or build something else. The design and the build are in
[`fpga/`](../fpga/).

## What it can do so far

Both pictures show the same signal: pulses of about 10 µs, 100 times a second.

| Normal | Peak detect |
|---|---|
| ![The pulses are missing](screenshots/scope-peak-off.png) | ![The pulses are visible](screenshots/scope-peak-on.png) |

At this setting the scope keeps one reading every 80 µs, so it usually misses a
pulse. With peak detect, the FPGA checks every reading the converter makes and
keeps the extremes.

It also picks the trigger edge itself, and it doesn't pause for 200 ms between
captures the way stock does. All of this is experimental and tested on one
scope. The normal firmware still uses stock's bitstream.

## Try it

A prebuilt copy of the design is in the repository, so this needs only the
firmware tools from the [README](../README.md):

```bash
cd firmware && make guest-ownfpga-coldtrace
cd .. && python3 scripts/iap_flash.py flash firmware/build/firmware.bin
```

`iap_flash.py` needs the scope in its own upgrade mode (MENU + Power). If it was
running any firmware with the stock bitstream, power it off completely first:
hold POWER until "Goodbye", unplug USB, wait until the screen is dark, then plug
it back in. The FPGA keeps its old design until then, and the scope screen says
"Old FPGA design running" instead of drawing a trace.

The **Acquire** key in the CH1 and CH2 menus picks how samples are made:

- **Normal** keeps one converter reading per sample and drops the rest.
- **Peak** keeps the smallest and largest, so short pulses show. Only Vpp is
  shown: frequency, Vrms and duty need evenly spaced samples.
- **Average** keeps the mean of 64 to 4,096 readings. Noise drops, and signals
  smaller than one converter step become visible. Anything faster than about
  half the sample rate fades out, and so do short pulses.
  Readings of a signal only one converter step high can be off by 30%, because
  the converter's steps are not equally wide.

The same 100 mV sine, about five converter steps high:

| Normal | Average |
|---|---|
| ![A ragged staircase](screenshots/scope-average-off.png) | ![A smooth sine](screenshots/scope-average-on.png) |

## How it fits together

```
CH1 input -> front end -> ADC --8 bits--> \
                                           FPGA --SPI--> processor -> screen
CH2 input -> front end -> ADC --8 bits--> /
```

- **The ADC** is an AD9288: two 8-bit converters in one package, each with its
  own clock. The FPGA makes both clocks.
- **The FPGA** is a Gowin GW1N-2: 2304 LUTs, 1728 flip-flops and four block
  RAMs. It picks samples at the rate you chose, watches for the trigger, and
  stores a record of 1024 samples per channel.
- **The processor** reads each record over SPI, then measures and draws it. One
  extra wire tells it that a record was handed over.

The multimeter is a separate chip. The FPGA isn't involved in it.

## Why you can experiment

The firmware sends the bitstream to the FPGA at every boot, and it goes into
memory that is lost when the power goes off. A design that doesn't work gives
you a scope with no trace. Flash another firmware image and it's gone.

The care goes into the pins. The ADC drives its data pins, so never make those
outputs. Start from the pin map in `fpga/cap3.cst`.

After booting a **stock** bitstream, the FPGA stops accepting a new one until it
loses power. Between our own images that isn't needed.

## Making a change

1. Edit `fpga/rtl/cap3_top.v`.
2. Add a check for it to `fpga/tb/tb_cap3_top.v`. Then break your change on
   purpose and make sure the check fails.
3. Run `./build.sh`.
4. Run `make ownfpga-header` in `firmware/` to pick up the result, then build and
   flash as above.

Step 2 paid for itself with peak detect. Breaking the part that restarts a
capture when the mode changes still passed every test, so that case wasn't
being tested at all.

## What misled us

Each of these cost real time. The links go to the full stories.

- **We watched an input with nothing connected to it.** It read a steady value,
  and we took that to mean the converter was ignoring the signal. Put a known
  signal on each input first.
  ([The pin that was a clock](devlog/2026-12-17-the-pin-that-was-a-clock.md))
- **One data bit was stuck, and our test signals couldn't show it.** None of
  them crossed the middle of the range. Sweep the whole range.
  ([same entry](devlog/2026-12-17-the-pin-that-was-a-clock.md#correction-ch1s-top-bit-was-stuck))
- **We blamed the toolchain's carry chains for two other bugs.** Constants that
  should have been 1 weren't, and one cell's settings overwrote another's.
  ([Constants that weren't](devlog/2026-12-17-constants-that-werent.md))
- **The chip was held in reset the whole time.** Every register sat still while
  the logic around it looked fine.
  ([The reset was always on](devlog/2026-12-17-the-reset-was-always-on.md))
- **Copying stock nearly made things worse.** Its 200 ms pause would have moved
  a trigger stall to other frequencies instead of fixing it.
  ([We stopped copying the trigger](devlog/2026-12-18-we-stopped-copying-the-trigger.md))

The pattern: a steady, believable wrong number. Every measurement needs
something in it with a known right answer.

## Ideas to pick up

About a quarter of the logic is free. All four block RAMs are in use, but each
mode could load a design of its own. Nobody has built these yet.

**For the scope**

- Triggers on pulse width, missing pulses, or a serial pattern
- Longer records, in a design that gives up the second recorder's block RAMs

**As something else**

- **Logic analyzer.** Two digital channels, enough for I2C. One bit per sample
  instead of eight gives recordings about eight times longer.
- **Radio receiver.** Tune, filter and decode signals up to about 6 MHz. It
  would need an antenna and probably an amplifier.
- **Lock-in amplifier.** Measure a tiny known signal buried in noise, with the
  scope's own generator as the reference.
- **Precision timer.** Frequency, jitter, and the delay between two signals.

As far as we have traced the board, the FPGA can only listen: it connects to the
two converters and the processor, and the signal generator belongs to the
processor.

## The pads on the board

[@maksidze](https://github.com/maksidze) traced these in June 2026 and posted photos.

**Component side:** five gold pads in a row beside the FPGA and its 25 MHz crystal
([where](https://github.com/DavidClawson/OpenScope-2C53T/issues/18#issuecomment-4697856785), [labelled](https://github.com/DavidClawson/OpenScope-2C53T/issues/18#issuecomment-4701892586), third picture). From the end nearest
the FPGA's small capacitor to the crystal end:

| Pad | FPGA pin (QN48) |
|---|---|
| TMS | 8 |
| TCK | 9 |
| TDI | 10 |
| TDO | 11 |
| 5th pad | **unknown** |

[@sbarisic](https://github.com/sbarisic) confirmed the four JTAG pads on a second unit
(2026-12-24): the FPGA read each pad separately, 12 of 12 times
([measurements](https://github.com/DavidClawson/OpenScope-2C53T/issues/18#issuecomment-8042097856)).

**Back side:** four round gold pads near the screen connector, the SPI bus between the
processor and the FPGA ([photo](https://github.com/DavidClawson/OpenScope-2C53T/issues/18#issuecomment-4701460713)): SCK = PB3, MISO = PB4, MOSI = PB5,
CS = PB6.

> ⚠ **Don't assume the 5th pad is 3V3 or ground.** Some of our older notes said 3V3. That was
> a guess; we know of no measurement.

### Got the case open? Three checks we'd love

A multimeter is enough, no soldering. Switch the scope off, unplug USB and disconnect the
battery first.

1. **What is the 5th pad?** From photos, sbarisic thinks it goes to an oscillator. Check it for continuity to a point marked `GND`, then to the
   `3V3` hole beside `SWDIO`.
2. **Do TMS, TCK, TDI or TDO reach the processor?** Check each against the processor's pins.
   If all four do, the firmware could load the FPGA over JTAG, with no wires. sbarisic
   saw no sign of a connection while the scope was running, but only this check rules it out.
3. **What do they connect to on the way?** A resistor to `3V3` or `GND` matters to anyone
   who wants to use them.

Post what you find on [#18](https://github.com/DavidClawson/OpenScope-2C53T/issues/18), "no
connection" included.

**If you go on to wire up a JTAG adapter:** load the FPGA's SRAM only, never its flash. The
flash holds a design from the factory that we have no copy of.

### Extra inputs?

**The four JTAG pins work as ordinary inputs.** sbarisic suggested it and then
[showed it](https://github.com/DavidClawson/OpenScope-2C53T/issues/18#issuecomment-8042097856): with the FPGA's own pull-ups and pull-downs, each pin read back its own
level. That could add four digital inputs, for example for a
[logic analyzer](design/fpga_design_library.md).

- **Not tested yet:** a signal from outside, and using them as outputs.
- **In the build:** `--jtag_as_gpio` was not enough, because our `GOWIN_PACK_STOCK_CFG=1`
  setting copies stock's `JTAG_EN` back in. sbarisic left entry `(21, 1)` out of that copy.
- They are bare 3.3 V pins with no protection that we know of, and JTAG may not work while
  they are inputs.

## Going deeper

- [`reverse_engineering/fpga-bitstream/`](../reverse_engineering/fpga-bitstream/README.md):
  how stock's bitstream was decoded, with the tools and the full progress log
- [The devlog](devlog/README.md): the same work as short stories

Tried something, or have an idea that isn't here? Open an issue. Results that
didn't work are useful too.
