# Switching FPGA designs across a reset

This experiment for [EXP-107](https://github.com/DavidClawson/OpenScope-2C53T/pull/182)
uses one MCU application with two compressed FPGA designs in internal flash.
A software reset runs the ordinary cold configuration and settings path again.
The switch requires no firmware swap, persistent selection, external storage
allocation or change to the bootloader. It interrupts USB and discards unsaved captures.

## What ran on hardware

**100 of 100 round trips passed on one 224 KiB FNIRSI 2C53T.** The device ran
the [combined backport](https://github.com/sbarisic/OpenScope-2C53T/blob/55a85363a981933141ef083dbcf9452300941e40/docs/validation/main-backports-gen/README.md)
with **Instrument and USB Streaming** designs (reported build `153ff1ab`).
The new **Scope and Pattern** guest below still needs its own hardware run.
These measurements establish a baseline for switching across resets.

![Time from each switch request to a verified USB reply for 100 round trips](round-trips.png)

[Download the 100 per-cycle records (CSV)](round-trips.csv)

| Direction | Minimum | Median | Mean | P95 | Maximum |
| --- | ---: | ---: | ---: | ---: | ---: |
| Instrument → Streaming | 3.125 s | 3.156 s | 3.1583 s | 3.182 s | 3.188 s |
| Streaming → Instrument | 2.757 s | 2.7785 s | 2.7776 s | 2.791 s | 2.797 s |

The run took **11 min 18.921 s** from the start of cycle 1 to the end of
cycle 100 on 28 December 2026. Each direction measures the host request
through the first verified capabilities reply in the target mode, including
reset, USB enumeration and host polling. P95 uses nearest rank. The total
also includes the capture and verification work between switches.

1. With both 10× probes on built-in GEN and output off, select Oscilloscope
   and verify fresh paired captures at timebase index 4 (125 MS/s).
2. Request Streaming, reconnect by USB serial number and verify mode and
   build. Capture a short deterministic ramp at 500 kS/s (source 1, divisor
   25). Stop and require a known final sample count.
3. Check every 512-byte block. At zero-based offset `i` in block `j`,
   expect `(i ^ (i >> 8) ^ j) & 255`. Restart block numbering each session.
   Compare the sample counter, block offsets, received bytes and stop report.
4. Request Instrument, verify the reply, then read two paired frames. Require
   advancing frame IDs within each boot and matching channel IDs for each
   pair. Both channels returned 1,024 samples at 125 MS/s on every return.

Across **200 switches**, all **14,520 blocks** (7,434,240 samples) matched.
There were zero receive errors, sample mismatches, rejected blocks or gaps.
All 100 stops were confirmed. The last cycle returned to live acquisition.
The original timebase and DC meter mode were restored afterward. Short
digital ramps exercise data integrity. They cannot establish sustained
throughput, analog accuracy or trigger stability with a real signal.

## Build the two-design guest

Follow the [FPGA toolchain setup](../../../fpga/README.md) and normal
[firmware build prerequisites](../../building.md). The packer
uses host liblz4. From the repository root on Linux run

```sh
bash fpga/build.sh --switch-scope
bash fpga/build.sh --switch-pattern
make -C firmware test-fpga-switch test-fpga-packing
make -C firmware test-fpga-switch-images
```

The last target builds `guest-fpga-switch` and compares its reader output
byte for byte with both uncompressed designs on the host. The guest binary
is `firmware/build-fpga-switch/firmware.bin`. Ordinary builds still select
one design. The two FPGA builds have separate output directories and each
runs the identity, capture, hold, speed, timing and PLL checks.

| Design | ID | Version | Wire bytes | Stored bytes including header | Diagnostic bytes 64–575 |
| --- | ---: | ---: | ---: | ---: | --- |
| Scope | 1 | 1 | 115,638 | 52,458 | constant `0x80` |
| Pattern | 2 | 1 | 115,638 | 50,316 | `(i ^ (i >> 8)) & 255` |

Both variants keep the scope capture logic. The pattern lives only in
diagnostic command `0x0E`. Here `i` is the absolute byte index including
the opcode at index 0. Bytes 30 and 31 carry the ID and version. Reads
`0x04` and `0x05` always return the converter windows.

## Bench procedure for this guest

Use a recoverable bench unit with the guest installed, stable USB, GEN off
and no external circuit. Close other serial clients. Select Oscilloscope,
RUN and AUTO triggering, use a fast timebase and allow settings to settle.
The following shell commands are alternatives to the Python runner.

| Shell command | Action |
| --- | --- |
| `fpga design` | Read and verify the current design twice. |
| `fpga design pattern` | Request a restart from Scope into Pattern. |
| `fpga design scope` | Request a restart from Pattern into Scope. |

A request message only announces intent. After each restart, reconnect and
require a fresh `fpga design` response with the expected name, ID, version
and `verified=512`. The firmware checks the signature and every byte of
the diagnostic tail on both passes. A pending settings write, active
generator, modal UI, capture log, non-idle loader or unavailable acquisition
pause prevents a switch. Leave the controls alone during the test.

With pyserial installed, replace `COM16` with the device port. The first
command only checks the design. The second requests **200 resets** starting
from Scope and writes one CSV row per completed round trip.

```sh
python3 scripts/fpga_switch_bench.py --port COM16
python3 scripts/fpga_switch_bench.py --port COM16 --cycles 100 > switch.csv
```

The runner follows the USB serial number, sends each reset once and checks
for fresh paired captures after returning to Scope. Its timing includes
the status and diagnostic queries, which differ from the capabilities
query in the backport graph. Stop on any mismatch. After a successful
run, use [exp22_stability.py](../../../scripts/exp22_stability.py) with
`--trigger-only` and its separate JDS6600 setup to check trigger stability.

## Reset and recovery

The acquisition task parks between transactions. The switch puts the
converters on the slow engine for 20 ms before reset, a precaution learned
from switching out of 125 MS/s on the backport. The guest stores a tag
and its complement in retained RAM and consumes them once. A clean software
reset can honor the selection. Power-on, watchdog, malformed and stale
requests default to Scope. A valid switch starts Oscilloscope for that
boot without changing the saved startup mode.

Each upload checks the payload role, length, block framing and expanded CRC
before transfer. Boot checks the running design before acquisition starts.
If Pattern fails verification, a reset with the consumed request selects
Scope. If Scope fails too, the guest displays a recovery message and waits
for POWER or the normal MENU + RESET recovery procedure. A manual reset
with no request also returns to the default design.
