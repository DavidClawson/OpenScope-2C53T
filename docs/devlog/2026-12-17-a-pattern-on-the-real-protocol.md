# A pattern on the real protocol

*2026-12-17, bench unit #1. FPGA work, branch `fpga-hello`.*

With hello world passing on the open toolchain
([The tie went to the PLL](2026-12-17-the-tie-went-to-the-pll.md)), the
question became what the FPGA work is actually for. The answer we settled on:
an open FPGA image that can run in place of stock's, measured by the tests the
scope firmware already passes, plus a few things stock can't do. That means
faster refresh (stock holds every capture for ~189 ms), a real rising/falling
trigger in hardware, and an adjustable trigger position. Copying stock byte for
byte is not the goal; we've spent months working around some of its habits.

The first rung is the readout: can an image we built talk to the scope
firmware exactly the way stock's does?

## The test

A small design answers the scope's channel reads with a known pattern
instead of ADC samples: CH1 gets a sawtooth (sample *i* is *i* mod 256), CH2 a
slow ramp (*i* / 4). The firmware is the normal `guest-coldtrace`, unchanged,
except that it loads this image. Its acquisition loop has no idea anything is
different.

```
5 frames x 2 channels, read at 60 MHz: 10,240 / 10,240 samples exact
487 read pairs in 88 s, 0 timeouts
```

The demo trace disappeared and the scope drew the sawtooth and the ramp.
The header bytes before each record came back as designed, including a frame
counter that advanced on every read.

## A pin identified on the way

The image also drives the one other output pin stock's image uses, pin 32,
pulsing it once at the end of each CH1 read. Our firmware counts falling
edges on PC0, its "data ready" input. After 88 seconds: 487 reads, **487 PC0
edges**. So pin 32 of the FPGA is the MCU's PC0. Our netlist work had traced
that pin to stock's readout logic months ago, but nobody knew where it went on
the board.

## Next

The next rung replaces the pattern with the real ADC on CH1, using the capture
front end that already reproduces stock's capture in simulation. A signal
generator is wired to CH1 for it.

Images: `guest-tp-coldtrace` on `fpga-hello`; results in the branch's
[bench doc](https://github.com/DavidClawson/OpenScope-2C53T/blob/fpga-hello/docs/fpga_hello_world_bench.md).
