# The reset was always on

*2026-12-17, bench unit #1. FPGA stage S1, branch `fpga-hello`.*

> **Follow-up, later the same day:** the carry-chain guess below was wrong.
> The cells were fine; two other bugs fed them bad inputs. With both fixed,
> hello passes with carry chains on. See
> [Constants that weren't](2026-12-17-constants-that-werent.md).
>
> **Second follow-up:** apicula didn't leave GSR undriven by design. Its chip
> database put GSR at tile (0,0), a PLL input, so the tie went there. See
> [The tie went to the PLL](2026-12-17-the-tie-went-to-the-pll.md).

Earlier today's devlog, [The clock never arrived](2026-12-17-the-clock-never-arrived.md),
ended with a diagnosis: the open toolchain's flip-flops never clocked because
nextpnr carried the clock over local wiring rather than the FPGA's global
clock network. **That diagnosis was wrong.** The clock path was not what kept
the flops frozen. With the real cause fixed and one more workaround, the hello
world image built entirely with the open toolchain passes on the FPGA:

```
HI:OK S:48454C4F D:+1 LB:4/4
frames 48454C4F00000007 / …08,  …09 / …0A,  …0B / …0C
```

## Testing the clock theory

The obvious test was to give the open toolchain exactly the vendor's clock
route. A rebuilt nextpnr can route a pad clock onto the global network, and
with the flip-flops pinned to the same spot the vendor uses, every hop of the
clock path came out bit-identical to the vendor's working build.

It loaded (`CFG:0003F460 D1`) and its flops were **still frozen**. So the clock
route was not the cause, or at least not the only one.

## The bits nobody set

Diffing that build against the vendor's, outside the logic tiles, turned up
eight bits in one corner tile that stock and the vendor both set and we
didn't. They connect the global set/reset (GSR) input to VCC.

GSR is active low: while it's low, every flip-flop is held at its reset value.
apicula assumes an input with nothing driving it reads high, so it sets no
bits. On the silicon, an undriven GSR evidently counts as asserted. Every
flop was being held in reset the whole time. That matches every frozen result
we'd seen, including the "frames all zero" from the first hello image.

The earlier devlog said diag3 and diag4 ruled GSR out. They didn't:

- diag3 tied the wrong wire. The GSR input is wire `C4` of tile (0,1), but diag3
  used `C4` of tile (0,0), which is a PLL input. It also tied it low, which
  asserts reset anyway.
- diag4 copied four of stock's chip-wide tiles into our build, but not the
  one that holds the tie.

The fix for now is a small wrapper around apicula's packer that sets those
eight bits.

## Then the counters

With GSR tied, the flops came alive, but the hello image still failed. Its
output read `4845 0000 4845 0000` instead of `4845 4C4F` plus a counter. The
first 16 bits were right. Then the 6-bit bit counter jumped from 15 to 48, and
the frame counter never advanced. Moving the clock onto the global network
changed the wrong pattern but didn't fix it, and nextpnr reported no timing
problem in either build.

Both counters are built on the FPGA's hardware carry chain. The vendor's
working hello uses carry chains too (38 of them), so the chip handles them
fine. Our toolchain must be writing them differently. The control was to build
the counters from ordinary lookup tables instead (`synth_gowin -noalu`), on
the global clock, with GSR tied:

| image | GSR tied | carry chains | clock | result |
|---|---|---|---|---|
| hello (first build) | no | yes | local wiring | all zeros: flops held in reset |
| hello-gsr | yes | yes | local wiring | flops clock; counters wrong |
| hello-gclk-gsr | yes | yes | global | counters wrong |
| **hello-noalu-gsr** | **yes** | **no** | **global** | **`HI:OK`, counter +1 every read, 3/3 runs** |

That build passed first time.

The clock route did matter in one way. On the no-carry-chain build, local-wire
clocking fails nextpnr's own hold-timing check (up to 2 ns of clock skew
between neighbouring flops). So the passing image uses the global clock, and
that's the right default from here on.

## Where this leaves S1

S1 is now reached with both toolchains. Our firmware loads a design we wrote,
and it runs, whether Gowin's tools built it or the open ones did. The open
build currently needs two workarounds. Both are toolchain bugs to fix properly
in our FPGA repo:

1. **GSR:** the packer should tie GSR high itself whenever a design has
   flip-flops, rather than relying on a wrapper.
2. **Carry chains:** compare our carry-chain bits against the vendor's to find
   what's encoded wrong. Until then, `-noalu` works, at the cost of more logic.

The lesson repeats one from this project's early months: a negative result is
only as good as the experiment that produced it. diag3 "ruled out" GSR by
testing the wrong wire, and that made the wrong theory look proven for a day.

## Still on a branch

None of this changes the firmware on `main`. The four images from today are
Makefile targets on `fpga-hello` (`guest-hello-noalu-gsr` is the passing one),
with the readings in the branch's
[bench doc](https://github.com/DavidClawson/OpenScope-2C53T/blob/fpga-hello/docs/fpga_hello_world_bench.md).
