# S2 RTL rebuild — directory notes

Custom-bitstream effort stage **S2** (docs/09-custom-bitstream-plan.md in the
analysis repo): receiver + command decoder in clean RTL, validated against the
decoded stock behavior rather than re-derived from scratch.

## Layout

```
rtl/spi_receiver.v        physical-layer SPI SI receiver — faithful port of the
                          M28-decoded stock FSM (14 flops / 15 LUT4 cone across
                          tiles R16C8/R16C9/R17C14). Every signal carries its
                          stock-cell provenance in comments.
rtl/spi_protocol.v        protocol layer — CSN framing + MSB-first byte assembly
                          + first-byte command latch. Functional (clean-room),
                          NOT a structural clone: see Design decision 6.
rtl/spi_cmd_router.v      exchange packetizer: byte stream -> exchange events
                          (raw view + len==2 write-pair heuristic with the
                          documented (05,00) ambiguity caveat).
rtl/window_model.v         behavioral capture-window model: run/gate/halt shape
                          per verified facts ([F] tags), address semantics as
                          labeled [H]/[A] slots (nothing guessed silently).
rtl/s2_core_top.v          S2 integration top: protocol -> router -> window as
                          one design (dual clock pins, minimal observability);
                          receiver deliberately NOT instantiated until the LW
                          merge question has evidence (header documents why).
rtl/adc_front.v           S3 capture front end: behavioral DDR sampler
                          ( IDDRC-semantics mirror) + portable assembly core;
                          channel wrappers pin the two verified layouts
                          (CH1 8 pads BASE_B=8, CH2 7 pads BASE_B=9); hole
                          policy from M52 truth tables; acceptance PASS 16/16
                          incl. 0-mismatch golden-file cross-validation (M53b).
tb/tb_m28_replay.v        acceptance test: replays the canonical stock trace
                          (work/stock/m28_trace.log via tools/m46_gen_vectors.py)
                          and demands EXACT 14-bit state equality on every edge.
tb/tb_spi_protocol.v      protocol acceptance test T1-T6 (arm-write replay,
                          CS-high flush silence, mid-byte abort+recovery,
                          3-byte exchange, empty exchange, back-to-back).
tb/tb_pipeline.v          end-to-end T-P1..T-P8: pads -> protocol -> router ->
                          window; arm-write arms, fill-to-capacity halts
                          (one-buffer-then-halt pathology), re-arm restarts.
tb/m28_vectors.hex        generated projection of the trace (sentinel-terminated).
scripts/run_s2_sim.sh     receiver one-command regenerate+compile+replay.
scripts/run_s2_proto_sim.sh  protocol one-command compile+run.
scripts/run_s2_pipeline_sim.sh end-to-end pipeline one-command run.
scripts/run_s2_syn.sh     synthesis smoke: [receiver|protocol|all] through
                          yosys synth_gowin -> nextpnr -> gowin_pack.
tools/m46_gen_vectors.py  trace -> hex vector converter (lossless projection).
tools/m47_synth_harness.py scalar-port wrapper + bonded-pin CST generator.
```

## Status & acceptance

- **spi_receiver.v: PASSES its acceptance test** — 79/79 transitions exact
  over the 80-row captured trace (M28's historical "80/80 edges" counts rows;
  this counts transitions between them — same data, same standard, stricter
  comparison than the original conditional relation checks).
- Run: `scripts/run_s2_sim.sh` → expect `PASS: 79/79 transitions exact`.
- **spi_protocol.v: PASSES T1-T6** — five stock arm-writes stream byte-exact,
  CS-high flush ignored, partial bytes dropped with recovery, edge cases quiet.
- Run: `scripts/run_s2_proto_sim.sh` → expect `PASS: ... clean (T1-T6)`.
- **Pipeline (protocol+router+window): PASSES T-P1..T-P8** — the doc-09 S2
  clause "arm sequence reproduces M34 window behavior in sim" at mechanism
  level: arm-write opens the window, gate = run & ~done, fill freezes at
  capacity (halt pathology), re-arm restarts. Address semantics remain
  labeled [H] slots pending decode.
- Run: `scripts/run_s2_pipeline_sim.sh` → expect `PASS: pipeline ...`.
- **s2_core_top synthesis smoke (M49): GREEN** — 209-cell netlist, 46 tiles,
  packed .fs (`scripts/run_s2_syn.sh s2core`). Utilization context: ~99
  LUT-family + 48 ALU + 79 FF vs die capacity (2304 LUT / 1728 FF class) ≈ 5%
  — enormous headroom for S3/S4. Cross-run note: cell census wiggles slightly
  with cst changes (synthesis not bit-deterministic here); sizes of all three
  smoke .fs files are byte-identical at 597,906 despite distinct md5s — size
  appears content-independent at this scale (mechanism uninvestigated).
- **Synthesis smoke (M47): both modules flow Verilog→bitstream** through
  yosys synth_gowin → rebuilt nextpnr → gowin_pack
  (`scripts/run_s2_syn.sh all`; artifacts in work/s2_synth/, gitignored-scale
  outputs). Protocol module's async CSN clear verified to land on real DFFC
  CLEAR pins in the post-synthesis netlist (net ≡ u_dut.csn → CLEAR of all 12
  state FFs), not muxed into D.

## Design decisions (recorded for review)

1. **Faithful equations, named signals.** Phase counter, gate Z, SI capture,
   6-stage shift and tap are the M28-verified relations verbatim; q0/q1/q2
   next-state comes from the extracted LUT INITs (55a8/6ccc/7788) under the
   calibrated convention index = I0+2·I1+4·I2+8·I3 (calibration anchors:
   a0a0→A&C, cc00→B&D, 8888→A&B, 0001→NOR4). Their all-zero fixed-point
   property holds exactly (0 ∉ any minterm set), matching M28's observation.
2. **q5_one constant**: stock R16C9_DFFE_5 has VCC-tied D (powers up 1 by
   design); modeled as constant, included in the state word at bit 6.
3. **lw/gate input exposed** (stock LB21): tie-0 reproduces the verification
   trace; the real stock carrier is hypothesized CSN-equivalent (M29/M31) —
   integration decision deferred to the protocol layer.
4. **SIM_PRELOAD parameter**: hierarchical deposit in the TB handles row-0
   preload; the DUT's `initial` block is generate-guarded so synthesis builds
   (SIM_PRELOAD=0) rely on board GSR like the stock image does.
5. **Physical layer only** (superseded by decision 6+7 below, kept for history).
6. **Protocol layer is functional, not structural** (M47). The stock receiver
   provably has no CSN input (M28), so stock byte-alignment cannot originate
   in that chain — it lives in the unresolved LW layer (policy_spi roots
   R16C9_Q0/Q1/Q2). spi_protocol.v implements the framing functionally
   (standard slave byte counter + async-cleared state); merging or replacing
   paths waits on the LW question. Wire spec sources are cited in the module
   header ([W1] stock harness conventions, [W2] MCU-side doc, [W3] observed
   arm-writes) with the addr→val working interpretation flagged.
7. **CSN-as-async-clear is load-bearing physics, not style** (M47 falsification
   log): an earlier synchronizer-chain design was falsified in sim because a
   slave clocked only by SCLK cannot observe a CS gap while the bus idles
   (zero edges ⇒ zero observations; mode 3 parks SCLK high between exchanges).
   Frame boundaries smeared across exchanges and swallowed whole frames. The
   async-clear formulation makes end-of-exchange discard structural. Consumers
   get levels (framed/bitcnt/frame_cmd) to sample at their own edges; the
   final byte's (valid,payload) pair is deliberately sticky-until-next-posedge
   so it survives exchange close. Post-GSR register initializers double as
   sim/silicon agreement (Gowin packs them as FF INIT).
8. **Strobes on a parked bus are LEVELS** (M48 falsification): a "1-sclk-period"
   pulse persists indefinitely when no SCLK edges follow (mode-3 idles HIGH and
   halts between exchanges) — downstream sequential consumers MUST edge-detect
   episodes (window_model [A4] does) or they re-fire every tick (fill counter
   pinned at 0 in the first sim run). Observers likewise: net-event sensing,
   not edge-sampling, or final-exchange events go missing until the next
   exchange's first edge. Same idle-physics family as decision 7.
9. **TB discipline learned the hard way** (M47): declaration initializers and
   `initial` blocks race at t=0 in unspecified order — driving csn before the
   initializers land corrupted exactly the first exchange (falsified, then
   fixed with a #1 settle). Also: after the last bit, the bus parks HIGH with
   no trailing negedge, so edge-sampling consumers need a retire tick to
   collect the final sticky pair (baked into exchange_close).

## Next increments (S2 continued)

- [x] ~~Protocol layer: CSN-framed byte assembly~~ (M47, functional layer;
      structural parity with stock's LW-based alignment still open)
- [ ] Semantic command decoder: what each of the five arm-write addresses does
      to the capture windows (gated on window-behavior parity below).
- [ ] Arm-sequence reproduction in sim (0108/0203/0600/0700/08AD → window
      behavior parity with M34's decoded cones; m_capture.py +force_run gives
      the reference behavior).
- [x] ~~Synthesis pass~~ (M47: both modules pack to .fs; see Status).
- [ ] TX direction / response mux (FPGA→MCU SO path, M34 readout cones).
- [ ] Integration: single top combining receiver+protocol (+ eventually PLL),
      region constraints steering toward stock cone locality.
- [ ] Logic-analyzer capture comparison when bench access happens (doc 09 S2
      validation clause).
