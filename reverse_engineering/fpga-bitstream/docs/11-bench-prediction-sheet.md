# 11 — Bench prediction sheet: the ADC-clock measurement (S0 item 2)

> **RESULT, 2026-12-24: 125.00 MHz** at both converters (AD9288 pins 14 and 47), under stock
> V1.2.0, at all seven time settings tried from 10 ns to 500 ms per division. Measured by
> [@StarF666](https://github.com/StarF666) with an R&S HMO1002 on one unit
> ([#183](https://github.com/DavidClawson/OpenScope-2C53T/issues/183), with the probe points). This is the first row
> of the prediction table: the divider values are literal. Not measured: the duty cycle and
> the phase between the two clocks. The rest of this page is as written before the measurement.

> Written 2026-12-10 after M42 §4 + the DS100/UG286 doc pass. One Saleae
> channel, one probe point, maximum information: this measurement settles
> H-FREQ-SEM, arbitrates D1(a)-vs-(b) rate planning, and reconciles (or kills)
> the old "250 MS/s" claim.

## What to measure

The clock the FPGA forwards to the ADC: the ODDR at the left edge (site
IOL5A/R5C1 area, ODDR instance R5C1_ODDRC_B per M35), its output net on the
IOL5B side / the ADC clock pin. Frequency-counter mode on the Saleae; note
duty cycle too (an ODDR clock forwarder should show ~50%).

## Established facts (sources in parens)

- Stock PLL config decoded bit-exact from tile (1,0)/ttyp-88 (M40/M41):
  INSEL=CLKIN0 (dedicated input), IDIV=1, FDIV=2, FBSEL=CLKFB3,
  DIVA=10, DIVB=8, DIVC=4, DIVD=4, CKA-D enabled. Round-trip exact.
- This die family's PLL primitive is **PLLO** (four-channel), not the generic
  single-output rPLL: UG286 §5.3 device table lists GW1N-2/GW1N-1P5 explicitly;
  §2.3.1 is the die-exclusive architecture section (Fig 2-3: IDIV/FBDIV loop →
  VCO → channels A-D with ODIV.x(1-128) + phase/duty/enable stages).
- PLLO formula chain (UG286 §5.3): fCLKOUTA = fCLKIN×FBDIV/IDIV;
  fVCO = fCLKOUTA×ODIVA; fCLKOUTX = fIN_ODIVX/ODIVX (fIN default = fVCO);
  fPFD = fCLKIN/IDIV.
- Datasheet limits, GW1N-1P5/GW1N-2 column (DS100 Table 3-21): CLKIN/PFD
  3-400 MHz, **VCO 400-800 MHz** (C7/C6 speed grades), CLKOUT 3.125-800 MHz.
  (C5/I4 grade: VCO 320-640.) Board oscillator: 25 MHz (M-era finding; the
  internal-OSC alternative modes include exactly 25/62.5/125 MHz per DS100
  Table 3-9 — same numbers, suspiciously convenient).
- Consumer map (M33/M35): F5→GB20 (77 IDDRC capture writes), F6→GB50 (ODDR→
  ADC forward), F4→GB60 (dcs/system), F7 unconsumed. Which physical channel
  (A/B/C/D) feeds which pin wire (F4-F7) is NOT yet known — the prediction
  below is therefore a SET, not a number.

## The consistent solution (literal attr values + PLLO formulas + 25 MHz input)

| quantity | formula | value | datasheet check |
|---|---|---|---|
| fPFD | 25/1 | **25 MHz** | ∈ [3,400] ✓ |
| fCLKOUTA | 25×2/1 | **50 MHz** | ≥3.125 ✓ |
| fVCO | 50×DIVA(10) | **500 MHz** | ∈ [400,800] ✓ (dead center) |
| fCLKOUTB | 500/DIVB(8) | **62.5 MHz** | ✓ |
| fCLKOUTC | 500/DIVC(4) | **125 MHz** | ✓ |
| fCLKOUTD | 500/DIVD(4) | **125 MHz** | ✓ |

Every constraint satisfied simultaneously with zero fudge factors — strong
evidence the fuse values are literal ratios under the PLLO model (the earlier
"impossible 50 MHz VCO" contradiction came from applying the SINGLE-output
rPLL formula set; M42 §4 tags this resolution).

## Prediction & discrimination table

Measured ADC-clock frequency ⇒ conclusion:

| measurement | reading | follow-ups |
|---|---|---|
| **125 MHz** | F6 ← channel C or D | Literal model CONFIRMED. ADC runs 125 MS/s (or 250 MS/s if the ADC DDR-samples — would finally reconcile OpenScope's old "250 MS/s" note!). Check GB20's rate separately if a second probe point is ever accessible. |
| **62.5 MHz** | F6 ← channel B | Literal model CONFIRMED; 62.5×2(DDR)=125 MS/s variant also plausible. |
| **50 MHz** | F6 ← channel A path | Literal model likely; but then fVCO=500 still holds internally — fine. |
| **none of {50, 62.5, 125}** | an assumption broke | Branches: (i) FIN ≠ 25 MHz at CLKIN0 (measure/inspect the osc-to-PLL path); (ii) DIV attr values are indices, not literals (then re-derive from the observed value ladder); (iii) B/C/D cascade stage active (DS100 note [1]: cascaded channels divide by an extra 128 — would show as very low rates like 500/8/128≈0.49 MHz); (iv) my channel↔pin assumptions are wrong in a way that changes which ratio reaches F6. Each branch predicts different companion rates — re-run this sheet's arithmetic against the measurement. |

Cross-checks that need NO probe (already usable):
- M33 rate-crossing: capture-write domain (F5/GB20) must run meaningfully
  faster than the 25 MHz read domain — all three candidate rates qualify ✓
  (no discrimination, but rules out catastrophic misreads like the 0.49 MHz
  cascade case being healthy).
- 62.5 MHz sitting just above the ~60 MHz SPI3 ceiling is consistent with
  SPI3 being the bottleneck between two faster internal domains.
- "250 MS/s" reconciliation ONLY works via 125 MHz + DDR (or a 250 MHz direct
  — which the datasheet VCO≤800 with DIV≥... makes unlikely from 25 MHz
  input: max reachable = 25×FBDIV_max... with literal FDIV=2 capped at 50×...).

## After the measurement

1. Update docs/09 open-items: H-FREQ-SEM → resolved/narrowed; fill the actual
   ADC-clock number into the architecture doc (doc 07) rate plan.
2. Finalize D1: with real rates known, choose (a) no-PLL (if everything needed
   ≤ 25-50 MHz class... unlikely now) vs (b) explicit config — and pick the
   custom divider set inside the now-documented valid ranges (stock's config
   is a known-good reference point: 25 in → 500 VCO → {50, 62.5, 125}).
3. If 125 MHz shows up: revisit the SPI3 readback budget analysis in doc 07
   (sample rate vs transfer rate split) with real numbers.
4. Pin the channel↔wire mapping (open item): if a second probe becomes
   available later, F5/GB20 and F4/GB60 test points complete the picture.

## Repro / provenance

- Decode + round-trip tooling: tools/m40_pll_tile10.py, tools/m41_stockrep_pack.py
- Full-flow replication demo: work/s1b_pll/run_stockrep_fullflow.sh
- Doc sources: UG286 §2.3.1 + §5.3 (cdn.gowinsemi.com.cn/UG286*.pdf),
  DS100 Table 3-21 (+ note [1]) and Table 3-9 (DS100-*.pdf). Citations logged
  in docs/06-progress-log.md M42 addendum 2.
