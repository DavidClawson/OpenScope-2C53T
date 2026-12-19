# The pin that was a clock

*2026-12-17, bench unit #1. FPGA work, branch `fpga-hello`.*

> **Corrected 2026-12-18:** CH1's top bit was stuck at 1 in this image. The
> numbers below hold, but a CH1 signal that crosses mid-scale comes out wrong.
> See [the correction](#correction-ch1s-top-bit-was-stuck) at the end.

The second rung of the FPGA ladder
([A pattern on the real protocol](2026-12-17-a-pattern-on-the-real-protocol.md))
was the real ADC on CH1: replace the test pattern with samples, put a signal
generator on the input, and see the signal. It took about twenty images. Most
of them were spent on the wrong question, so this entry records both what
worked and how we got pointed the wrong way.

## Where it ended

```
JDS CH1 = 1 kHz, 1 Vpp      JDS CH2 = 300 Hz, 2 Vpp

timebase      CH1                   CH2
12.5 kS/s     1000 Hz, 1.08 Vpp     300 Hz, 2.07 Vpp
25 kS/s       999.9 Hz, 1.06 Vpp    300.2 Hz, 2.05 Vpp
50 kS/s       1000 Hz, 1.04 Vpp     300 Hz, 2.07 Vpp
```

Both channels, in order, at true frequencies, from a bitstream built with the
open toolchain. The firmware is the normal scope build, which loads this image
instead of stock's. The voltages go through the scope's existing calibration,
unchanged. Stock reads the same 1 Vpp signal as 53 ADC counts peak to peak;
ours reads 53 to 54.

## The symptom

The first capture images read one ADC bus as a near-constant value with a
little low-bit noise. Sine on, sine off, DC up, DC down: no change. With stock's
bitstream, same cable, same firmware, the sine was there. So something in our
bitstream was different, and we went looking for it.

## The long way round

Each of these was a real difference from stock, and each got fixed:

- **Input banks at 1.2 V.** The packer set a bank's I/O voltage only from its
  outputs. Two banks hold nothing but ADC data inputs, so they fell back to
  1.2 V receivers on 3.3 V signals.
- **A corner pad filed under the wrong bank.** It dragged a third bank's
  voltage with it.
- **Stock's PLL.** Our designs ran the ADC from fabric logic. To use stock's
  PLL we had to find three things it needs that the open tools didn't do: the
  specific clock spines stock pairs with each PLL output (on any other spine
  the output was dead), a block of boilerplate configuration bits, and
  constant ties on every one of its control inputs. Left floating, as our
  builds had them, the PLL never locked. With all three it locked, the first
  time we have run it with our own design.
- **Global pin-role bits** (DONE/READY as GPIO and friends), which change
  dedicated pins that never show up in a design's pin list.

After all of that, every pad, bank, clock route and configuration bit we could
compare matched stock, and a full dump of the MCU's registers matched too.
The bus still sat at its constant.

## The pin

Stock's bitstream drives four FPGA output pins. We had identified three. The
fourth, IOR1A, had been tested by holding it high and then low, with no effect
either time.

Looking at how stock drives it finally gave the answer. It isn't a plain
output. Stock puts an output DDR register on it, clocked by the same PLL output
that clocks the ADC, with its two data inputs tied 0 and 1. The pin on IOL5B
that we already knew was the ADC clock uses the same register with the inputs
tied 1 and 0. So IOR1A carries **the ADC clock in antiphase**. The board's
AD9288 is two converters in one package with a separate clock input each. This
is the second clock.

Our designs couldn't produce it. The open toolchain's chip database has no DDR
register at that corner of the chip, so nothing could be placed there; the
best we could do was drive the pin as a plain level. The image that worked
forwards the inverted clock through the fabric instead.

## The bus we were watching

The other half of the story is less flattering. The right-hand bus started
moving as soon as IOR1A carried a clock, and that bus had the sine on it. That
is physical CH1. The bus we had watched through every earlier image was CH2,
and its constant value had a simple cause: **nothing was connected to CH2**. A
working converter with no input reads a steady value, and we read that as "the
ADC ignores the signal" through two rounds of work.

One cheap test would have shown it on the first day: put the generator on each
input in turn and check that a signal shows up somewhere. We never had a
positive control on the bus we were drawing conclusions from. This project has
been caught this way before: a stable wrong number, with nothing in the test
that had a known right answer.

So the record needs correcting:

- **The PLL work did not unblock capture.** The working images run the ADC
  from the fabric clock. The PLL fixes stay, because they make our images match
  stock and the full sample rate will need them, but they weren't the cause.
- **The PLL frequencies we measured are withdrawn.** The on-chip counters
  stopped being believable once the clock routing changed (one started reading
  about 1 GHz), so the earlier "225 MHz" isn't trustworthy either.

## Next

Step 3 is parity, measured by the scope's own regression tests. That needs a
trigger first: this image fills, holds and hands records over, but it ignores
the trigger level register. The trigger is also where the "better than stock"
items live (a hardware rising/falling select and an adjustable trigger
position), so it gets built with those in mind.

The proper fix for IOR1A, the missing DDR register in the chip database, is
on the list too. The full sample rate needs both converters clocked from the
PLL the way stock does it.

Images: `guest-cap2-coldtrace` on `fpga-hello` (bitstream M64i); results in
the branch's
[bench doc](https://github.com/DavidClawson/OpenScope-2C53T/blob/fpga-hello/docs/fpga_hello_world_bench.md).

## Correction: CH1's top bit was stuck

*Added 2026-12-18.*

This entry says both channels are live. CH1 was live on seven of its eight
bits. Bit 7, the top one, was wired to a placeholder pad that always reads 1.
The real pin is IOR1B, the neighbour of the clock pin this entry is about.

With the generator off, we stepped CH1's offset across its range and read the
raw ADC byte, before and after moving bit 7 to IOR1B:

```
offset DAC    1200  1800  2200  2500  2700  3100  3400
before         128   181   233   142   168   220   255
after            0    52   105   143   168   220   255
```

Before the fix, every value in the lower half of the range came out 128 too
high. After it, the byte climbs steadily from 0 to 255.

**What still stands:** the amplitudes and frequencies in the table above.
Those CH1 signals sat entirely in the upper half of the range, where bit 7
really is 1. CH2 uses the other bus and was not affected.

**What doesn't:** any CH1 signal that crosses mid-scale. Its lower part was
shifted up by half the range, so the trace was folded. The M64i image
(`guest-cap2-coldtrace`) has this bug.

**How we missed it:** the image reports which bits it has seen at 0 and at 1.
That report showed bit 7 had never been 0, and we logged it as "every bit
toggling". The test signals couldn't show the problem either, because none of
them crossed mid-scale. It surfaced when the scope's regression suite tried to
centre CH1 and refused to start. A sweep across the full range is the check
that should have come first.

The fix is in the next image, the one with the trigger:
[We stopped copying the trigger](2026-12-18-we-stopped-copying-the-trigger.md).
