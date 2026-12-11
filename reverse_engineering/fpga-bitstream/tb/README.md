# Testbenches — runnable standalone

These three testbenches need no workspace artifacts beyond what's here.
Run from **inside this directory** with any Icarus Verilog:

```sh
# S2 receiver acceptance: replay the stock FSM trace, demand exact state
iverilog -g2005 -o /tmp/rx.vvp tb_m28_replay.v ../rtl/spi_receiver.v
vvp /tmp/rx.vvp          # expect: PASS: 79/79 transitions exact

# Protocol layer (CSN framing / byte assembly / abort recovery)
iverilog -g2005 -o /tmp/pr.vvp tb_spi_protocol.v ../rtl/spi_protocol.v
vvp /tmp/pr.vvp          # expect: PASS: ... clean (T1-T6)

# End-to-end pipeline (pads -> protocol -> router -> window model)
iverilog -g2005 -o /tmp/pl.vvp tb_pipeline.v \
    ../rtl/spi_protocol.v ../rtl/spi_cmd_router.v ../rtl/window_model.v
vvp /tmp/pl.vvp          # expect: PASS: pipeline pads->window all clean
```

## Provenance of `m28_trace.log`

Behavioral projection captured from a simulation of the unpacked stock
netlist under the M28 tie-0/spi policy (columns: `t si csn clk9 clk17 st`,
`st` = 14-bit state word in STATE_BITS order). It contains stimulus edges and
observed flop states only — no netlist content. The full capture toolchain
(`tools/m28_fsm.py trace`) runs against the analysis workspace's netlist; this
file ships so the replay test above is self-contained.

`m28_vectors.hex` is the lossless TB-friendly projection of that log
(generator: `tools/m46_gen_vectors.py`); regenerate after any trace change.
