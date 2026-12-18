# FPGA hello world — bench checklist

**Status (2026-12-17): S1 PASSES ON THE OPEN TOOLCHAIN, carry chains included.**
`guest-hello-strictvcc-cls3-gsr` (yosys + nextpnr + apicula with three GW1N-2 fixes)
reads `HI:OK S:48454C4F D:+1 LB:4/4`. The vendor-built image passes too. See
[Open toolchain: the faults](#open-toolchain-the-faults-2026-12-17).

The first bitstream authored with the open toolchain (yosys +
nextpnr-himbaechel + apicula with the GW1N-2 patches), loaded by the proven
bit-bang loader in place of the stock scope image. If it works, every later
custom image (the S2 core, the S3 capture front end) has a load path that is
already proven on this chip.

Design source and build: the `fpga-2c53t` repo, `hello/` (`hello_top.v`,
`hello.cst`, `tb_hello.v`, `build.sh`, `stockshape.py`). Image notes:
[`firmware/fpga/hello_top.notes.txt`](../firmware/fpga/hello_top.notes.txt).

## What the image does

It uses only the four SSPI pins, in the directions stock already uses them:
the MCU drives SCK, MOSI and CS, and the FPGA drives MISO and nothing else. No
clock source, PLL or block RAM. The MCU's SPI clock paces it.

| Test | MCU does | Expect |
|---|---|---|
| Loopback | CS high, MOSI 0/1/0/1 | MISO 1/0/1/0 (`MISO = ~MOSI`) |
| Signature | CS low, 64 clocks, twice | `48 45 4C 4F` ("HELO") in both frames |
| State | same two frames | frame counter (last 4 bytes) advances by exactly 1 |

MISO keeps its pull-up, so a dead or unconfigured FPGA reads `FF…`, which
cannot pass: "HELO" contains zero bits, and the loopback checks both levels.

## Desk checks already done

- **RTL:** `tb_hello.v` passes when sampling at the rising edge and 20 ns
  after it (the way `bb_xfer()` reads). Negative controls: a slave that
  shifts on the rising edge fails, and so does a counter that steps by 2.
- **Timing:** nextpnr reports no violations. An earlier counter clocked by CS
  failed hold timing and was redesigned.
- **SSPI release:** `--sspi_as_gpio` sets exactly one fuse bit (frame 3, byte
  148, bit 1), and stock's bitstream has the same bit set.
- **Readback:** `gowin_unpack` on the image passes every frame CRC. The only
  output buffer is IOB5B (pin 17, MISO), the inputs are on SCLK, CS_N and SI,
  and there are no tristate or bidirectional buffers.
- **Shape:** `stockshape.py` re-emits the stock bitstream byte-identically
  (all 722 frame CRCs and the 0x0A checksum `0x2377`), then gives our design
  the same header and 722-frame layout. Both packings unpack to identical
  netlists.
- **Firmware:** each image carries only its own payload (byte search of the
  `.bin`), and the stock payload is absent.

## Procedure (unit #1, case closed)

1. The usual guest-build caveat applies: back up the calibration page first if
   this unit's has never been backed up (#28). Unit #1's has.
2. `make guest-hello` (in `firmware/`). Flash `build/firmware.bin` through the
   factory IAP drive.
3. **Power-cycle the FPGA: hold POWER → "Goodbye" → unplug USB → replug →
   boot.** Required, not optional: a configured FPGA (stock image or hello)
   closes its config port until it loses power, and an IAP reboot does not
   remove power. Without this step the loader cannot get in.
4. Switch to scope mode and read the bottom debug strip:
   - line 3 `CFG:` — `D1` means DONE_FINAL is set: the chip accepted the image.
   - line 4 — `HI:OK S:48454C4F D:+1 LB:4/4` means the user logic is live and
     answering.
5. Over USB (CDC enumerates on these builds since EXP-100): from
   `tools/openscope_host`, `python3 -m openscope shell fpga hello` reruns the
   test and prints both raw frames and the loopback count, and
   `python3 -m openscope screenshot hello.png` records the debug strip. Use
   the CLI, not the MCP server: `fpga hello` takes over the SPI3 pins, so the
   MCP server refuses it at every level (`NEVER_SHELL_ROWS` in `device.py`).
6. If `HI:OK`: flash `make guest-hello-native` and repeat 2–4. That answers
   whether the chip needs stock's 722-frame shape or takes apicula's own
   466-frame output as is.
7. **Return to a normal build:** flash `guest-coldtrace` and power-cycle again
   (step 3). Until that power cycle the FPGA still holds the hello image and
   the scope shows an empty grid: no record ever arrives.

## Reading the result

| `CFG` D | line 4 | Meaning |
|---|---|---|
| 1 | `HI:OK …` | Hello world. Open-toolchain images load and run on this chip. |
| 1 | `HI:NO S:FFFFFFFF` | Image accepted but MISO undriven: SSPI_AS_GPIO or the pin map. |
| 1 | `HI:NO` other `S:` | Logic runs but the protocol is off: timing or bit order. Rerun `fpga hello` for the raw frames. |
| 0, error nibble `E` ≠ 0 | — | The engine received and rejected the image: header/CRC handling. Try the other packing. |
| 0, `E` = 0 | — | Nothing reached the config engine: most likely step 3 was skipped. |

Nothing here can damage the board. The image lives only in FPGA SRAM, drives
a single pin that only the FPGA ever drives, and is gone after a power cycle.

## Bench results, unit #1 (2026-12-16/17)

| Image | Built by | `CFG` | Line 4 / probe | Meaning |
|---|---|---|---|---|
| (before the power cycle) | | `00000000 D0` | `HI:NO S:00000000 LB:2/4` | The config port stays closed until a true power cycle, as expected. |
| `guest-hello` | open toolchain | `0003F460 D1` | `HI:NO S:00000000 LB:4/4`, frames all zero | Accepted and running. CS high gives a working inverter by hand, but the shift register never moves. |
| `guest-diag2` | open toolchain | `0003F460 D1` | probe: qp always 1, qn always 0 | Two flops frozen at their power-up values: no clock edge ever arrives. |
| `guest-vdiag2` | Gowin EDA | `0003F460 D1` | probe: 6/6 OK | The same Verilog: preset, clear and clock edge all work. |
| **`guest-vhello`** | **Gowin EDA** | **`0003F460 D1`** | **`HI:OK S:48454C4F D:+1 LB:4/4`, 3/3 runs** | **Hello world. The counter advances every frame (`…07`, `…08`, `…09`).** |

What this settles:

- **The load path is proven.** The bit-bang loader, the stock-shaped packing
  and the pin map all work for a design that isn't stock's. This was the
  question S1 existed to answer.
- **The open toolchain's output is where the fault lies.** It configures the
  chip and its combinational logic works, but its flip-flops never change.
  (This first read blamed the clock routing. That was wrong; see below.)
- **The vendor toolchain is a usable fallback.** Gowin EDA Education, targeting
  `GW1N-UV1P5QN48XFC7/I6`, emits our chip's exact IDCODE (`0x0120681B`), and
  its bitstreams load through this loader unchanged after `stockshape.py`.

The two A/B images, `guest-diag2` and `guest-vdiag2`, stay in the Makefile;
probe them with `python3 scripts/fpga_probe_diag2.py` (USB shell, not MCP).

## Open toolchain: the faults (2026-12-17)

| Image | Change | `CFG` | Line 4 / probe | Meaning |
|---|---|---|---|---|
| `guest-diag2-gclkpin` | global clock, every hop bit-identical to `guest-vdiag2` | `0003F460 D1` | probe: qp always 1, qn always 0 | Still frozen, so the clock route was not the cause. |
| `guest-hello-gsr` | `guest-hello` + GSR input tied high (8 bits) | `0003F460 D1` | `HI:NO S:48450000`, frames `4845000048450000` | **The flops clock.** The counters miscount. |
| `guest-hello-gclk-gsr` | the same, on the global clock | `0003F460 D1` | `HI:NO S:08400840 D:+0` | The counters still miscount. |
| **`guest-hello-noalu-gsr`** | **no carry chains, global clock, GSR tied** | **`0003F460 D1`** | **`HI:OK S:48454C4F D:+1 LB:4/4`, frames `…07/08`, `…09/0A`, `…0B/0C`** | **Hello world from the open toolchain.** |

1. **GSR.** The chip's global set/reset input is active low. Stock and the
   vendor tools both tie it high explicitly (8 routing bits in one corner
   tile). apicula leaves it unconnected, assuming that reads as high. On the
   silicon it doesn't: every flop is held at its reset value. That is why
   `guest-hello` and `guest-diag2` were frozen.
2. **Constants that weren't.** Once the flops clocked, the counters miscounted.
   The carry-chain cells themselves were fine. nextpnr fed their constant-1
   inputs through "VCC" connections that have no configuration bits at all, and
   on this chip some of those read 0. Removing those connections from nextpnr's
   chip database (`guest-hello-strictvcc-gsr`) fixed the counting. (The first
   version of this section blamed the carry-chain encoding; that was wrong.)
3. Clocking over local wires really does fail hold timing (nextpnr flags it
   on the no-carry build), so the passing images use the global clock.
4. **A packer bug that depends on placement.** With counting fixed, every frame
   came back rotated by 24 bits: two bits of the bit counter never preset. A
   LUT placed in the tile's `LUT6` made apicula write default settings for a
   flop-less "slice 3", and three of those bits are slice 2's set/reset
   configuration. They switched slice 2's preset flops to plain reset flops.
   Fixing the packer (`guest-hello-strictvcc-cls3-gsr`, 3 bits different) passes.
   The earlier carry-chain images had this bug too, so their failures mixed both.

| Image | Change | `CFG` | Line 4 | Meaning |
|---|---|---|---|---|
| `guest-hello-strictvcc-gsr` | carry chains, strict VCC, GSR tied | `0003F460 D1` | frames `00000348454C4F00`, `…04…`, counter +1 | Counting works; frames rotated 24 bits |
| **`guest-hello-strictvcc-cls3-gsr`** | **+ packer fix** | **`0003F460 D1`** | **`HI:OK S:48454C4F D:+1 LB:4/4`, frames `…07/08`, `…09/0A`, `…0B/0C`** | **Hello world, open toolchain, carry chains on** |

5. **The GSR tie, made native.** The real cause of fault 1: apicula's chip
   database put this chip's GSR input at the wrong tile, (0,0), whose `C4` wire
   is a PLL input. nextpnr ties GSR high automatically, so it had been tying
   the PLL. With the location corrected, nextpnr routes the tie itself and the
   unmodified packer packs it. `guest-hello-m60-nativegsr` passes with no
   wrapper. It was routed afresh, so it also re-checks fixes 2 and 4.

| Image | Change | `CFG` | Line 4 | Meaning |
|---|---|---|---|---|
| **`guest-hello-m60-nativegsr`** | **GSR bel moved in apicula's chipdb; no wrapper** | **`0003F460 D1`** | **`HI:OK S:48454C4F D:+1 LB:4/4`, frames `…07/08`, `…09/0A`, `…0B/0C`** | **Same pass, built by the plain toolchain** |

The fixes live in `fpga-2c53t`: `tools/patches/0014` (GSR bel location; the
older `hello/diag/gsrtie_pack.py` wrapper is obsolete), nextpnr's
`gowin_arch_gen.py` behind `NEXTPNR_GOWIN_STRICT_VCC=1`, and
`tools/patches/0013` (packer). Build: `work/m60_gsr/build.sh`. All the images
above are Makefile targets on this branch.

## S4 step 1: a test pattern over the real readout protocol (2026-12-17)

`guest-tp-coldtrace` is the normal `guest-coldtrace` firmware, unmodified,
loading an open-toolchain image (`fpga-2c53t` `rtl/tp_top.v`) that answers the
scope's own channel reads with a known pattern: CH1 a sawtooth (sample i =
i & 0xFF), CH2 a slow ramp (i >> 2).

| Check | Result |
|---|---|
| Every sample, 5 frames × CH1+CH2, read at 60 MHz | **10,240/10,240 exact** |
| Reads / timeouts | 487 pairs in 88 s, 0 timeouts |
| Header bytes | `xx C3 04`, `xx C3 05`; frame counter advances |
| PC0 edges vs reads | **487 = 487: FPGA pin 32 drives the MCU's PC0** |

Check it yourself: `openscope scope --frames 5 --channels 1,2 --out f.csv`,
then compare against `max(0, pattern - 28)` (the firmware's ADC offset).

## S4 step 2, passed: CH1 live from the ADC (2026-12-17)

`guest-cap2-coldtrace` (M64h bitstream, `rtl/cap2_top.v` in fpga-2c53t) shows
a JDS6600 sine on CH1 from our own bitstream:

| JDS on CH1 | Span (counts) | Reported freq |
|---|---|---|
| 0.5 Vpp, 2 kHz | 29 | 4000 Hz |
| 1.0 Vpp, 1 kHz | 54 (stock: 53) | 2000 Hz |
| 2.0 Vpp, 500 Hz | 123 | 1000 Hz |

Two things were wrong, and between them they hid every earlier attempt:

1. **IOR1A is CH1's converter clock.** Stock drives it with an ODDR in
   antiphase to the ADC clock on IOL5B. The open toolchain cannot place an
   ODDR on that pad (apicula has no IOLOGIC bel there), so the M64h image
   forwards the inverted clock through the fabric. We had only ever held the
   pin high or low.
2. **CH1 is the bus our readout labels CH2.** The other bus read a constant
   because nothing was connected to that input.

**Both channels, in order, at true rates (M64i, same day).** With JDS CH1 =
1 kHz / 1 Vpp and JDS CH2 = 300 Hz / 2 Vpp:

| Timebase | CH1 | CH2 |
|---|---|---|
| 0x10, 12.5 kS/s | 1000 Hz, 1.08 Vpp | 300 Hz, 2.07 Vpp |
| 0x0F, 25 kS/s | 999.9 Hz, 1.06 Vpp | 300.2 Hz, 2.05 Vpp |
| 0x0E, 50 kS/s | 1000 Hz, 1.04 Vpp | 300 Hz, 2.07 Vpp |

(The M64h image above had the channels swapped and every rate at half its
label; M64i fixes both.)

Bench knobs (`openscope shell`): `spi3 xfer 0D 00..07` ADC clock source,
`spi3 xfer 0C 04` IOR1A = inverted ADC clock (the default on this image),
`spi3 xfer 0C 00/02/03` IOR1A off/low/high, `spi3 xfer 0E` + 23 × `FF`
diagnostics. After running a stock-bitstream image, power-cycle before this
one: stock closes the FPGA's config port.

## Hardware trigger (M66, 2026-12-18)

`guest-cap3-coldtrace` (`rtl/cap3_top.v` in fpga-2c53t): M64i plus a trigger.
It passes `scripts/exp22_stability.py --trigger-only` 21/21 on unit #1. It also
fixes CH1's bit 7, which is pad IOR1B and was stuck at 1 in every earlier image.

| Register | Meaning |
|---|---|
| `08 xx` | trigger level, raw ADC code |
| `09 xx` | bits 1..0: 0 either edge, 1 rising, 2 falling; bits 7..4: hysteresis in counts. The firmware writes `41` / `42` |
| `06 xx` | bit 0: trigger source, 0 CH1, 1 CH2 |
| `0D 10` / `0D 00` | stock-length ~200 ms hold after each capture on / off (default off) |

Capture interval, 201.2 Hz sine: 31 / 46 / 87 / 210 / 415 ms at 0x0E..0x12
(stock 223 / 244 / 284 / 408 / 613); `fpga pollgap 10` makes 0x0E 26 ms.

The bitstream is built with `synth_gowin -noalu`. The carry-chain build
answered SPI with constant bytes on the bench; cause open.

## Peak detect and time-ordered records (M67, 2026-12-18)

Same target, `guest-cap3-coldtrace`; bitstream `firmware/fpga/cap3_m67_peak.fs`.
Register `0A xx`: bit 0 = peak detect, bit 1 = records in time order (both 0 at
power-on). Shell: `fpga scope peak on|off`.

With peak detect on, samples come in pairs holding the lowest (even) and highest
(odd) ADC reading of two sample intervals, and the trigger compares every ADC
reading. Changing it restarts the capture, so no held record mixes formats.

Bench, unit #1, 2.5 kS/s:

| | off | on |
|---|---|---|
| 100 Hz pulses, 0.1 % duty (width not measured), found per record | 0 of 41 | 41 of 41 |
| 250 kHz sine, record span in counts | 10-14 | 109 |
| 50 Hz sine, record span in counts | 103 | 105 |
| first record after the switch mixed (10 switches each way) | 0 | 0 (8 before the AUTO fix) |

Trigger suite 21/21 with peak detect off (the edge-filter control on its 2.7 Hz
retry).

History: the `guest-cap1-coldtrace` images (M63) and the PLL work (M64) in
fpga-2c53t docs/06.
