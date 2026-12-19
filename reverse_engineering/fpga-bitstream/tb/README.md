# Testbenches — runnable standalone

These four testbenches need no workspace artifacts beyond what's here.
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

# S3 capture front end (DDR pads -> 18-bit words) vs the stock-derived golden vector
iverilog -g2005 -o /tmp/af.vvp -DGOLDEN_HEX=\"golden/golden_ch2_bsram3_lane_hi7.hex\" \
    tb_adc_front.v ../rtl/adc_front.v
vvp /tmp/af.vvp          # expect: PASS: adc_front acceptance clean (18 checks)
```

The `-DGOLDEN_HEX` override points the test at the copy in `golden/`; its
built-in default is the analysis workspace's path. Negative control: corrupt
ten lines of the golden file and T-B fails (`best rotation mismatches=10
(tolerance 8)`). Checked from this tree on 2026-12-15.

## Provenance of `m28_trace.log`

Behavioral projection captured from a simulation of the unpacked stock
netlist under the M28 tie-0/spi policy (columns: `t si csn clk9 clk17 st`,
`st` = 14-bit state word in STATE_BITS order). It contains stimulus edges and
observed flop states only — no netlist content. The full capture toolchain
(`tools/m28_fsm.py trace`) runs against the analysis workspace's netlist; this
file ships so the replay test above is self-contained.

`m28_vectors.hex` is the lossless TB-friendly projection of that log
(generator: `tools/m46_gen_vectors.py`); regenerate after any trace change.

## Provenance of `golden/`

Byte streams decoded from BSRAM dumps of a **gate-level simulation of the
unpacked stock netlist** (`tools/m_capture.py`, deterministic ramp stimulus;
the Aug-14 dumps and today's reruns are bit-identical — progress log M50b).
Like `m28_trace.log`, they are observed data only, with no netlist content.

| file | what | status |
|---|---|---|
| `golden_ch2_bsram3_lane_hi7.hex` | CH2 (BSRAM_3) `word[15:9]`, address order | **verified** 256/256 vs the regenerated ramp (M52); `tb_adc_front.v` T-B checks against it |
| `golden_ch1_bsram0_temporal.hex` | CH1 (BSRAM_0) words in temporal write order | proven equal to the dumped image by slot-level trace reconstruction (M54); the CH1 reference |
| `golden_ch1_bsram0_stream_{a,b}.hex` | CH1 lanes `word[17:10]` / `word[8:1]` | **superseded** M50b decode (the 55.8% fit, explained by M54's aliasing law); kept for the log's repro commands |
