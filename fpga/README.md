# Our own FPGA design for the 2C53T

The 2C53T's FPGA (a Gowin GW1N-2) is loaded by the firmware at every boot. This
folder holds a design we wrote ourselves and the open-source build for it. It
replaces FNIRSI's bitstream, and it does things stock's doesn't:

- **Edge trigger in the FPGA.** It captures the edge you asked for. Stock fires
  on both edges and the firmware throws the wrong ones away.
- **Whole records without a trigger.** When the level misses the signal, AUTO asks
  for a record instead of reading the memory while it is being written.
- **No pause after a capture.** Stock waits about 200 ms each time.
- **Peak detect.** At slow settings it keeps the lowest and highest of every ADC
  reading, so short pulses stay visible and can trigger.
- **Averaging.** Each sample can be the mean of 64 to 4,096 ADC readings, sent with
  8 more bits, so signals smaller than one ADC count become visible.

- **Up to 125 MS/s.** A second recorder with its own clock and memory handles the
  four fastest rates, on both channels at once. `scripts/speed_bench.py` checks
  every rate on the bench. FNIRSI clocks the converters at 125 MHz too.

It is **experimental** and tested on one unit. The normal firmware still uses
stock's bitstream.

New to this? Start with the [guide](../docs/fpga_guide.md): how the hardware
works, what misled us, and ideas to pick up.

## Build

Linux x86-64. On Ubuntu 24.04:

```bash
sudo apt install git curl build-essential cmake python3-dev python3-venv libboost-all-dev libeigen3-dev
cd fpga
./setup.sh      # once: fetches and builds the pinned tools into .toolchain/
./build.sh      # simulates, builds, checks; writes out/scope.fs
```

No Gowin software or licence is needed. The tools are Yosys, nextpnr and
[Apicula](https://github.com/YosysHQ/apicula), pinned to exact versions, with
the two patches in `patches/` that add this chip. `build.sh` runs the
testbenches beside the build and leaves no bitstream if one fails.

`./build.sh` should print this checksum for an unchanged design:

```
e5fe1c7980d15e5e3a3e309f95f1084a7a490a0086d52392d6646bf23e2dc838
```

To run it on a scope, put the result into the firmware and build that:

```bash
cd ../firmware
make ownfpga-header              # copies ../fpga/out/scope.fs into a C header
make guest-ownfpga-coldtrace
```

The [guide](../docs/fpga_guide.md#try-it) covers flashing.

## What's here

| Path | |
|---|---|
| `rtl/cap3_top.v` | the design |
| `tb/` | testbench, and a stand-in for the PLL |
| `cap3.cst` | pin map |
| `tools/stock_pll.py` | copies stock's PLL settings into ours and checks the result |
| `tools/check_timing.py` | refuses a build whose clocks are too slow, whose paths went untimed, or whose data pins' registers are far from their pins |
| `clocks.sdc` | what each clock must reach |
| `tools/stockshape.py` | gives the file the exact layout of the stock image |
| `patches/`, `chipdb/` | GW1N-2 support for Apicula and nextpnr |

The build reads stock's bitstream from `fpga_bitstream/` for the PLL settings
and for the fixed configuration bits we don't understand yet.

## Registers

The firmware talks to the design over SPI, one register byte and one or two data
bytes.
Stock's own registers keep their meaning; the rest are ours.

| Write | Meaning |
|---|---|
| `01 xx` | sample rate code, see below |
| `06 xx` | bit 0: trigger source, 0 = CH1, 1 = CH2 |
| `08 cc ff` | trigger level: raw ADC code `cc`, plus bits 7..4 of `ff` in sixteenths of a code. `ff` is optional; `08 cc` alone clears the sixteenths. Only averaged samples have fractions to compare |
| `09 xx` | bits 1..0: 0 either edge, 1 rising, 2 falling. Bits 7..4: hysteresis in ADC counts, or in eighths of a count while averaging |
| `0A xx` | bit 0: peak detect. Bit 1: send records in time order. Bit 2: averaging. Changing bit 0 or 2 restarts the fill |
| `0B hh ll` | trigger position: samples from the trigger to the end of the record, even, 2 to 65534, boots 512. The trigger is at index 1024 minus this; above 1024 the record starts after the trigger. Restarts the fill |
| `0C xx` | no trigger came: fire as soon as the fill is long enough. The record is whole and held as usual, but byte 2 of its `04`/`05` reads has bit 7 set. A trigger that came first wins |
| `0F xx` | fast rates only, boots 03. Bits 0 and 1: take CH1 / CH2 on the falling clock edge |
| `0D xx` | bits 2..0: ADC clock, 0 = 12.5 MHz at the slow rates, 4 = 125 MHz always, 3 = stopped. Bit 3: raw capture. Bit 4: stock's ~200 ms pause |

Opcodes `04` and `05` read the two channels. With averaging on, `14` and `15` read
the fractions of those samples, in 1/256 counts; read them before the `05`, which
ends the handover. `03` reads a status, and `0E` reads
diagnostics. The header of `rtl/cap3_top.v` has the details.

## Sample rates

| Code | Rate | Recorder |
|---|---|---|
| `00`-`04` | 125 MS/s | fast |
| `05` | 62.5 MS/s (stock: 50) | fast |
| `06` | 25 MS/s | fast |
| `07` | 12.5 MS/s | slow |
| `08` | 5 MS/s | fast |
| `09`-`14` | 2.5 MS/s down to 500 S/s, as stock | slow |

The slow recorder takes every ADC reading at 12.5 MS/s from the 25 MHz
oscillator. It has peak detect, and averaging from `0B` (500 kS/s) down. The
fast one has neither. It runs on the PLL's CLKOUTD, which stock sends to the
converters; it measured 125 MHz (2026-12-19, within 0.02%). CLKOUTD3, the clock stock records with,
measured 62.5 MHz on the bench (2026-12-18): stock records on both of its edges.

Both converter clocks leave through the output register beside their pin, as
stock's do, and in antiphase: IOR1A clocks CH1, IOL5B clocks CH2. The register at
IOR1A was missing from Apicula's database; `patches/` adds it.

Before this, the design knew only codes `0D` to `12` and ran every other one at
12.5 kS/s while the firmware showed the rate it had asked for.
`scripts/test_ownfpga_rates.py` now compares the two.

## Size

1725 of 2304 LUTs (75%), 1133 of 1728 flip-flops, and all 4 block RAMs.

## Open questions

- **Carry chains.** Built with the FPGA's carry chains, the design simulates
  correctly but answers every SPI command with the same bytes on the chip.
  `build.sh` avoids them with `-noalu`. We don't know the cause.
- **The PLL's frequencies.** Our on-chip measurements weren't trustworthy, so
  only the fast recorder uses the PLL. `scripts/speed_bench.py` measures its rate
  from a known signal.

## Licence

GPL v3, like the rest of the repository. The patches apply to Apicula (MIT) and
nextpnr (ISC).
