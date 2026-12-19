# Constants that weren't

*2026-12-17, bench unit #1. FPGA stage S1, branch `fpga-hello`.*

[The reset was always on](2026-12-17-the-reset-was-always-on.md) ended with
the open-toolchain hello world passing, but only after building its counters
from plain lookup tables instead of the FPGA's hardware carry chain. That
devlog guessed our toolchain was encoding carry chains wrong. **That guess was
wrong too.** The carry-chain cells were fine. Two other bugs were hiding
behind them, and with both fixed, hello builds the normal way:

```
HI:OK S:48454C4F D:+1 LB:4/4
frames …07/08, …09/0A, …0B/0C   (3/3 runs, carry chains on)
```

## Our cells versus the vendor's

The vendor's working hello uses carry chains too, so the obvious move was to
compare the two bit by bit. The slice settings matched. The lookup-table
contents didn't: the vendor's counter cells hold `F000`, ours `C03C`.

Decoding both showed they're equally valid half adders, written differently.
The vendor's ignores every input except the counter bit. Ours relies on two
inputs, C and D, being held at a constant 1. If either one reads 0, our cell
computes the wrong function.

## Where the 1s came from

nextpnr routes those constant 1s from the chip's VCC network. Tracing each
route back, 26 of the hops it used have **no configuration bits at all** in
the chip database. The toolchain treats such a wire as 1 for free. The vendor
never uses them; its constants go through VCC connections with real bits.

A cell-by-cell model of our two failing builds reproduces the exact frames we
read off the bench, but only if some of those zero-bit wires read **0**.
Same shape as this morning's GSR bug: an input the toolchain assumed was 1,
which the silicon doesn't hold at 1.

These zero-bit connections aren't specific to our chip's database. GW1NZ-1, a
part the open toolchain is tested on, has exactly the same set. Either they
happen to work there, or nobody has hit the case.

## The test

The test was to rebuild nextpnr's chip database without those connections,
keeping the few (flop clock enable, reset, clock) that stock's own image
proves are safe. Same design, same placement. The control database, built from
the same sources without the change, reproduced the failing image byte for
byte.

The new image's counter advanced by exactly 1 every frame, with the full
`HELO` signature. Fixed. But every frame came back rotated by 24 bits:

```
00000348454C4F00   (expected 48454C4F00000003)
```

## One more bug

A 24-bit rotation means the bit counter started at 39 instead of 63: two of
its six bits weren't being preset when chip select went high. Both sit in the
same slice of the same tile, and the readback showed that slice packed as
plain reset flops with set/reset disabled.

The packer had computed the right settings. Then nextpnr placed an unrelated
LUT in that tile's sixth LUT slot. That made the packer write default
settings for a "slice 3", which has no flip-flops on this chip. In the GW1N-2
database, three of those default bits are the same fuses as slice 2's
set/reset configuration. Writing them quietly turned slice 2's preset flops
into reset flops. The vendor only ever sets those bits when slice 2 has no
preset flops.

This one depends on placement, which makes it nasty: any larger design could
hit it at random. The fix stops slice 3's defaults overwriting slice 2's bits.
It changed exactly three bits in the image, and that image passed.

It also turned out that every earlier carry-chain image had this bug too, so
their failures were a mix of both. The A/B pair still separates them cleanly:
the VCC fix alone made counting correct, and the packer fix removed the
rotation.

## Where this leaves things

The open toolchain now builds hello normally, with three GW1N-2 fixes:

1. tie the global set/reset input high (this morning),
2. route constants only through VCC connections that have real bits,
3. stop "slice 3" defaults overwriting slice 2's flop settings.

Making those permanent in the toolchain, instead of a wrapper and a switch, is
the next job in our FPGA repo. Two of them may be worth reporting upstream.

Still bench-only and still on the branch: the images are Makefile targets on
`fpga-hello` (`guest-hello-strictvcc-cls3-gsr` is the passing one), with the
readings in the branch's
[bench doc](https://github.com/DavidClawson/OpenScope-2C53T/blob/fpga-hello/docs/fpga_hello_world_bench.md).
