# The pulses between the samples

*2026-12-18, bench unit #1. FPGA work, our own design.*

Our FPGA design can now catch pulses far too short for the sample rate. The
design also moved into this repository, and you can build it yourself.

![Ten captures of the same signal: pulses mostly missing, then all visible](../screenshots/scope-peak-detect.gif)

Yellow is a pulse of about 10 µs, roughly 100 times a second. These are ten real
captures: five in Normal, then five with peak detect on.

## Why they went missing

At this setting the scope keeps one reading every 80 µs. A 10 µs pulse usually
falls between two of them. One of the five Normal captures caught a pulse by
luck.

The converter isn't the limit. It makes 12.5 million readings a second at every
setting, and the slow settings throw nearly all of them away. Peak detect looks
at each one and keeps the lowest and highest in every stretch.

| Test at 2.5 kS/s | Normal | Peak detect |
|---|---|---|
| Short pulses found, out of 41 | 0 | 41, in 6 records out of 6 |
| Height of a 250 kHz sine | 10–15 counts | 109 counts |

The trigger checks every reading too, so a pulse you couldn't see before can now
start a capture.

It's the **Acquire** key in the CH1 and CH2 menus. With it on, only Vpp is
shown: a list of lows and highs has no even spacing, so frequency, Vrms and duty
would be wrong. The FFT and X-Y views switch back to normal samples by
themselves.

## Two things that slipped through

**A test that couldn't fail.** Switching modes has to restart the capture, or one
record holds both kinds of sample. We removed that restart on purpose to see the
simulation complain, and it passed. It has a check for that now.

**The mixed record happened anyway.** On the bench, 8 of the first 10 records
after switching on were part old, part new. The FPGA was right this time. In AUTO
the firmware stops waiting after a while and shows what's there, and that was a
half-filled buffer. It now starts its wait again at the switch: 0 of 10.

## You can build it

The design, its tests and the build are in [`fpga/`](../../fpga/), and there's a
[guide](../fpga_guide.md) with what we learned and ideas to pick up. No vendor
software is needed.

Trying the build in an empty container paid off. It failed at first, on a file
only our own machine could read. Then it worked, but each new install gave a
different bitstream from the same source. One tool builds its chip database in
an order that Python shuffles on every run. With that order fixed, two machines
with different compilers give the same file, byte for byte.

That file is the one we tested: the peak detect checks pass, and so do all 21
trigger scenarios.

## Still open

- It's tested on one scope. The normal firmware still uses stock's bitstream.
- We set the pulse width on the generator and didn't measure it separately.
- The trigger always sits in the middle of the record. Moving it is next.

Got an idea for what this FPGA could do? The guide has a list. Add to it.

Image: `guest-ownfpga-coldtrace`.
