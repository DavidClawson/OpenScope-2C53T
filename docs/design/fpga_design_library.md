# Switching FPGA designs at runtime

*2026-12-23, updated 2026-12-24. A plan; we haven't run any of it yet.* It picks up decision D6 in the
[custom bitstream plan](../../reverse_engineering/fpga-bitstream/docs/09-custom-bitstream-plan.md)
("multi-bitstream mode library"), which left two questions open: can the FPGA be
reloaded while the scope is running, and how long does it take?

## The idea

The firmware loads the FPGA at every boot, so the FPGA doesn't have to be the same
thing all day. Each mode could load a design built for it.

There are three ways to make an FPGA adapt:

| | How | Use it for |
|---|---|---|
| **Registers** | One design, settings written over SPI | Anything that is a number: frequency, baud rate, pattern, trigger level |
| **A library of designs** | Several finished bitstreams, one loaded per mode | Features that can't fit together or need the memory arranged differently |
| **Assembling blocks on the scope** | The firmware places and wires pieces | Not planned |

Assembling on the scope would need placement, routing and timing checks on the
MCU. We know of no partial reconfiguration on this chip, and our own builds show
how delicate the result is: with the same source, one placement seed passes and
another fails.

**The blocks belong in the source instead.** Shared Verilog modules (converter input,
SPI, trigger, sample memory) get combined into several designs on a PC, and each
result is tested before it ships.

**Rule: try a register first.** A second design is worth it only when the two features
compete for something the chip has too little of.

## What the chip has too little of

| | Total | Our scope design uses |
|---|---|---|
| LUTs | 2,304 | 1,725 (75%) |
| Flip-flops | 1,728 | 1,133 (66%) |
| Block RAMs | 4 (about 8 KB of samples) | **4** |
| PLLs | 1 | **1** |
| Hardware multipliers | 0 | - |

Block RAM decides most of it. Anything that needs its own memory has to replace
the scope.

## Candidate designs

| Design | What it gains from having the chip to itself | Doubts |
|---|---|---|
| **Logic analyzer** | 1 bit per sample. All four RAMs give about 32,000 samples on each of two inputs; the scope has 1,024 | Two inputs through the probes: enough for I2C or UART, not full SPI. The JTAG pads [can add four](../fpga_guide.md#extra-inputs), which would be enough for SPI, but they need soldering |
| **Tone hunter / receiver** | Watches without gaps, filters in the FPGA, sends the MCU a slow stream | No multipliers, so filters must be built from adders. Sensitivity unknown |
| **Precision timer** | Long counters, jitter and delay between inputs | May fit as a register mode of the scope |
| **Pulse-width and pattern triggers** | - | Try inside the scope design first: 25% of the LUTs are free |

The logic analyzer looks like the best first one: the gain is large and easy to
measure, and the MCU can do the decoding.

## What we know about reloading

- Our design loads over our design **after an MCU reset**, with no power cycle.
- FNIRSI's design loads over ours too.
- **Ours doesn't load over FNIRSI's.** Their design closes the configuration port, and
  only a power cycle opens it. So every design in the library must be our own, and a
  scope that has run FNIRSI's needs one power cycle first.
- The loader toggles the pins in software. Our hardware-SPI loader has never worked.
- `fpga configbb` runs the loader from the USB shell. It parks the capture task, loads,
  and restarts it. `guest-ownfpga-coldtrace` includes it.
- About 700 ms of the load is fixed waiting (100 + 600 ms) copied from stock's timing.
  Our design may not need it. The transfer itself has not been timed.

## A working example: sbarisic's Doom

sbarisic's [Doom for the 2C53T](https://github.com/sbarisic/OpenScope-2C53T/blob/712845876502159eb334c9aa28a24a2a0d0dbc95/docs/design/doom.md)
loads its own FPGA design, a small graphics chip, built with the toolchain in our
[`fpga/`](../../fpga/README.md). It is the first design we know of for this scope that
isn't a scope. This section comes from reading the code and notes at commit `7128458`; we
haven't run it.

**Loading live didn't work there.** Two designs are stored, a fast one and a slower
fallback. When the slower one was loaded over the running fast one, the FPGA still
answered with the old design's last tag. That register is written to start at 0, so either
nothing was loaded or registers survive a load. The notes don't say which. The fix was to
leave a note in RAM that survives a reset, restart the processor, and load the other
design on the way up. EXP-107 now checks for both causes.

**So a restart is a proven way to switch**, even if live loading turns out not to work here.

What we could reuse (GPLv3 like ours, with credit), from
[`gpu_bus.c`](https://github.com/sbarisic/OpenScope-2C53T/blob/712845876502159eb334c9aa28a24a2a0d0dbc95/firmware/src/doom/gpu_bus.c),
[`gpu_lz4.h`](https://github.com/sbarisic/OpenScope-2C53T/blob/712845876502159eb334c9aa28a24a2a0d0dbc95/firmware/src/doom/gpu_lz4.h) and
[`doom_pack.py`](https://github.com/sbarisic/OpenScope-2C53T/blob/712845876502159eb334c9aa28a24a2a0d0dbc95/fpga/tools/doom_pack.py):

| Piece | What it does | For |
|---|---|---|
| **LZ4 in 1 KB blocks** | Unpacks with about 35 lines of C and 1 KB of RAM. The PC side checks every block | Step 3 |
| **Dry run first** | Unpacks and checksums the whole design before touching the FPGA, then checksums it again while sending | Step 4 |
| **Test after loading** | Sends known data and compares the answers before using the design; steps the SPI clock up from slow | Step 3 |
| **Restart and load another** | The note in RAM is used once, so a bad design can't cause a restart loop | Plan B for switching |

What we would do differently: their loader reads the FPGA's status and ignores it, and its
designs answer with a fixed byte, not a name and version.

**The waits:** theirs are 100 ms before and 100 ms after the load. Ours adds 600 ms after,
to start stock's capture engine. That is a good reason to try cutting it in step 2.

## Test plan

Every step uses bench unit #1 and has a control that must fail. Use the
[experiment template](../experiments/TEMPLATE.md) for each write-up.

Steps 1 and 2 are ready to run: [EXP-107](../experiments/2026-12-23-107-fpga-reload.md),
`scripts/fpga_reload_bench.py`.

### Step 1: does a reload work while running?

Image: `guest-ownfpga-coldtrace`. **No new code.**

**The witness.** Loading a design over itself looks the same whether it worked or not, so
the test needs something a reload must change and the firmware never touches. Register
`0F` fits: it powers up as 3, the firmware doesn't write it, and the lowest two bits of
byte 29 in the `0E` reply report it. It only matters at the four fastest rates, so stay
at a slow one.

1. Read `0E`. Bytes 1 and 2 must be `C3 0E`, or the FPGA is running another design: stop.
2. Write 0 to `0F` and read it back.
3. **Control:** wait as long as a load takes, without loading. It must still read 0.
4. Run `fpga configbb`, read `0E`.

| Result | Meaning |
|---|---|
| `0F` = 3, design answers | The reload worked |
| `0F` = 0 | Nothing was loaded, or registers survive a load, whatever `configbb` printed. The script's `--restart` check, run first, tells them apart |
| No `C3 0E` | The FPGA lost its design. Try `configbb` again, then a power cycle, and note which one recovers it |

Then check that captures resume: `SPI3 OK` climbs and a known signal reads the right
frequency. **Expect the picture to be wrong at first.** The firmware remembers the edge,
record format and trigger position it last sent (`09`, `0A`, `0B`) and doesn't know the
FPGA forgot them. Changing the time/div should make it send them again. That is a gap in
the firmware, not a failed reload; step 3 fixes it.

**If it fails**, a mode change needs an MCU reset (load on the way up, as now). That is
slower but still usable, so the library survives. sbarisic's Doom already does this.

### Step 2: is it reliable, and how fast?

- Run the script with `--loads 100`. It leaves out about 10 more loads at random and must
  notice every one, or the run is void.
- Then, with new firmware code, time each part with the cycle counter: transfer, fixed waits, first good capture.
- Shorten the waits one at a time, 100 loads each.

**Pass:** 100 of 100. One failure needs explaining before going on.
**Target:** under 300 ms feels like a mode change; up to about 1 s needs a "Loading" screen.

### Step 3: two different designs

Build an image holding the scope and the test-pattern design (`tp_top.v`, which sends
known bytes, so every sample can be checked). It isn't in this repo yet and
has to be added first. Switch back and forth 100 times.

New code:
- the loader takes a pointer and length instead of one built-in table, and unpacks LZ4
  blocks as sbarisic's does;
- each design answers with **an ID and a version**. `C3 0E` only says "one of ours";
- after a load, the firmware drops what it remembers sending and writes every setting
  again. Until then the screen shows values the hardware doesn't have.

**Pass:** the ID is right every time, the test pattern has no wrong byte, and the scope
passes `exp22_stability.py --trigger-only` after the last switch.

### Step 4: break it on purpose

| Do this | Must happen |
|---|---|
| Flip one byte in the stored design | Refused by checksum, before the FPGA is touched |
| Stop a load halfway | Reported as failed; the scope design loads again |
| Switch while capturing at 125 MS/s | No hang, no old samples shown as new |
| Press buttons during a load | Ignored or queued |
| Boot FNIRSI's design, then switch | A clear "power off and unplug" message |

**The rule to prove:** any failed load ends with the scope design running, or a message
saying how to get there.

### Step 5: the first real design

A small logic analyzer: two inputs, a threshold for each, 1 bit per sample. Check it with
a UART signal of known text, then I2C. Compare its record length and decoding with the
scope design on the same signal. If it isn't clearly better, the library isn't worth it yet.

## Where the designs would live

One design is 115,638 bytes, but much of that is zeros. Ours shrinks to about 39 KB with
zlib, 59 KB with sbarisic's LZ4 blocks, or 63 KB with simple run-length coding of zeros.
**Start with LZ4:** zlib is smaller, but its unpacker is bigger and needs more RAM.

| Place | Room | Notes |
|---|---|---|
| **In the firmware** | About 320 KB free: 2 more designs as they are, 5 with LZ4, 8 with zlib | Always matches the firmware. Start here |
| **W25Q flash, `modules` region** | 512 KB: 4 as they are, 8 with LZ4, 13 with zlib | Can be added over USB without a new firmware, but needs version checks |

The W25Q has its own SPI bus, so a design could stream straight through with little RAM.

## Later: designs from other people

A PC or web tool could combine blocks, build, test and send the result over USB. Before
that, we need to know that a wrong design can't do harm: what happens if it drives a pin
that something else on the board is driving too? At the least, designs would have to be
built with our pin map.

## Decisions for later

1. Should the own-FPGA image become the default? The library depends on it, and it has been
   tested on one unit.
2. Is a load of up to a second acceptable when changing mode?
3. Does the logic analyzer come before pulse-width triggers, which need no library?
