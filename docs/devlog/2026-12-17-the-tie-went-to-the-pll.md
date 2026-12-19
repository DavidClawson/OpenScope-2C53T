# The tie went to the PLL

*2026-12-17, bench unit #1. FPGA stage S1, branch `fpga-hello`.*

[The reset was always on](2026-12-17-the-reset-was-always-on.md) found that
our toolchain never tied the FPGA's global set/reset (GSR) input high, so every
flip-flop sat in reset. The fix then was a wrapper that set the eight missing
bits by hand after packing. Tonight's job was to make that fix part of the
toolchain itself. It turned out the explanation in that devlog was wrong.

The toolchain was trying to tie GSR. nextpnr adds a GSR cell tied to VCC to
every design that doesn't have one. It just put the tie in the wrong place.
apicula's chip database gives every chip it doesn't special-case the same GSR
location, wire `C4` of tile (0,0). On our chip, that wire is an input of the
PLL. So every build quietly tied the PLL high and left the real GSR input,
`C4` of tile (0,1), floating.

That is the same wrong wire the old diag3 experiment tied: it took its
location from the same database.

The fix is one entry in the chip database, moving the GSR location to tile
(0,1). Rebuilding the database from unchanged sources gave a byte-identical
result first, so the only difference is that entry. With it, nextpnr routes the
tie by itself, through a connection with real configuration bits, and the
unmodified packer packs it:

```
HI:OK S:48454C4F D:+1 LB:4/4
frames …07/08, …09/0A, …0B/0C   (3/3 runs, no wrapper)
```

The router laid out the rest of the design differently this time, so the run
also re-checked this afternoon's two fixes
([Constants that weren't](2026-12-17-constants-that-werent.md)) on a fresh
layout.

Two of the three fixes are now plain toolchain changes. The third, keeping
nextpnr off the "VCC" connections that have no bits, still sits behind an
opt-in switch. Making it the default for this chip is next.

The image is `guest-hello-m60-nativegsr` on the `fpga-hello` branch; readings
are in its
[bench doc](https://github.com/DavidClawson/OpenScope-2C53T/blob/fpga-hello/docs/fpga_hello_world_bench.md).
