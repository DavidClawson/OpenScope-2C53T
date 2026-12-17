# FPGA hello world — bench checklist

**Status (2026-12-17): run on unit #1. The vendor-built image passes
(`HI:OK S:48454C4F D:+1 LB:4/4`); the open-toolchain image loads but its
flip-flops never clock. See [Bench results](#bench-results-unit-1-2026-12-16-17).**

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
  chip and its combinational logic works, but its flip-flops never see a
  clock. nextpnr can't yet route a pad clock onto this chip's global clock
  network, so it carries the clock to the flops over local wires. Stock and
  the vendor tools clock flops only from the global network. Fixing that
  routing is the next toolchain job; it happens in the `fpga-2c53t` repo.
- **The vendor toolchain is a usable fallback.** Gowin EDA Education, targeting
  `GW1N-UV1P5QN48XFC7/I6`, emits our chip's exact IDCODE (`0x0120681B`), and
  its bitstreams load through this loader unchanged after `stockshape.py`.

The two A/B images, `guest-diag2` and `guest-vdiag2`, stay in the Makefile;
probe them with `python3 scripts/fpga_probe_diag2.py` (USB shell, not MCP).

