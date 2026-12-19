# EXP-101 — input bandwidth, and what AUTO shows without a trigger

- **Date:** 2026-12-19
- **Unit:** bench unit #1
- **Build:** `make guest-ownfpga-coldtrace` (our own FPGA design, #156), image `speed5`
- **Status:** CONFIRMED (bandwidth, within the generator's tolerance); CONFIRMED (AUTO fault)

## 1. Problem
Our FPGA design samples at 125 MS/s, but nobody had measured how high a frequency
the analog input passes. FNIRSI advertises 50 MHz.

## 2. Hypothesis
Each channel is less than 3 dB down at 50 MHz on every range. Falsifier: a range
that is more than 3 dB down at 51.3 MHz.

## 3. Procedure
A JDS6600-60M sine, CH1 to CH1 and CH2 to CH2. 15 frequencies from 0.1 to 59.3 MHz in
shuffled order, ranges 0 to 8, 4 records each at 125 MS/s (0.1 MHz at 12.5 MS/s). A
sine of the known frequency is fitted to each record; its amplitude is the result.
Then 60 records of a 1 MHz square wave, laid over each other to rebuild the edge.

All of it again with the two cables swapped at the scope (180 points), and the trigger
level set to the middle of the signal on each range. The swap was checked by driving the
two outputs at different levels.

Range 9 was left out: the generator's 5 V limit gives it under 7 counts.

Scripts, data and logs: [`captures/exp101`](../../reverse_engineering/captures/exp101/).

**Preconditions verified by readback:** FPGA running our design (`0E` → `C3 0E`);
generator model register = 60; no record clipped.

## 4. Control

| control | expected | measured | passed? |
|---|---|---|---|
| Same tone at 12.5 and 125 MS/s, 5 frequencies to 51.3 MHz | same amplitude | within 1%; CH2 range 6 reads 2 to 3% lower at 12.5 MS/s at every frequency | yes |
| 1.03 MHz repeated at start, middle and end | no drift | within 0.6% | yes |
| Same range at two drive levels (ranges 1 to 5) | same response | within 0.5 dB | yes |
| Fit leftovers, first run | noise only | under 1.8 counts in all but 2 of 194 points | **no, see 5b** |
| Fit leftovers, cables swapped, level on the signal | noise only | under 1.8 counts in all 180 points | yes |

## 5. Results

### 5a. Bandwidth, generator included

Level at 50 MHz in dB relative to 1.03 MHz, and the −3 dB point in MHz. Each cell is
first run / cables swapped.

| Range | CH1 at 50 MHz | CH1 −3 dB | CH2 at 50 MHz | CH2 −3 dB |
|---|---|---|---|---|
| 0 | +0.1 / +0.1 | above 59.3 | −0.6 / −0.6 | above 59.3 |
| 1 | −1.0 / −1.0 | above 59.3 | −1.8 / −1.9 | above 59.3 / 58.9 |
| 2 | −1.3 / −1.2 | above 59.3 | −1.8 / −2.0 | above 59.3 / 58.3 |
| 3 | −1.1 / −1.0 | above 59.3 | −2.0 / −2.2 | above 59.3 / 55.8 |
| 4 | −1.5 / −1.5 | above 59.3 | −1.9 / −1.9 | above 59.3 |
| 5 | −0.5 / −0.3 | above 59.3 | −1.1 / −1.3 | above 59.3 |
| 6 | −1.6 / −1.4 | 58.7 / above 59.3 | −2.3 / −2.5 | 56.5 / 53.7 |
| 7 | −1.7 / −1.7 | above 59.3 | −2.4 / −2.4 | 55.7 / 54.7 |
| 8 | −1.5 / −1.5 | above 59.3 | −2.3 / −2.4 | 55.5 / 54.5 |

**CH2 rolls off earlier than CH1, and it is the scope.** With both runs, the scope's part and
the generator's can be told apart: CH2 is 0.4 to 1.0 dB below CH1 at 50 MHz, depending on
the range. The two generator outputs, cables included, differ by under 0.2 dB there and by
0.2 to 0.6 dB at 59.3 MHz.

The response rises first: up to +0.8 dB (10%) around 20 to 25 MHz.

Square-wave edge, 10 to 90%: 5.2 ns on CH1, 5.4 ns on CH2 (range 6), with 13% and 10%
overshoot; 5.2 and 5.5 ns with the cables swapped. That includes the generator's own
edge, so the scope's is no slower. By the usual 0.35 / rise time, about 65 MHz, in line
with the sweep.

### 5b. The two bad points: AUTO without a trigger
Both were on range 5 at 0.5 V, where the lowest point of the sine barely reached the
trigger level. AUTO then gives up waiting and shows the memory while the FPGA is still
writing it. Repeated with the level on and off the signal (6 records each):

| Rate | Level on the signal: phase breaks per record | Off the signal |
|---|---|---|
| 125 MS/s | 0 | 14.5 of 15 possible, and readings from 0 to 220 on a 75-count sine |
| 25 MS/s | 0 | 13 |
| 12.5 MS/s | 0 | 5.7 |
| 5 MS/s | 0 | 1.5 |
| 12.5 kS/s to 2.5 MS/s | 0 | 0.7 to 1.2 |

Records were clean again as soon as the level went back. Both points were retaken with
the level on the signal: range 5 at 0.5 V is −0.9 dB (CH1) and −1.6 dB (CH2) at 59.3 MHz.

A first run of this comparison is VOID: the "on" level had the wrong sign and missed the
signal, so nothing triggered in any of the three cases.

## 6. Blind spots
- **The generator's flatness.** Its manual allows ±5% below 10 MHz and ±10% above. If it
  was 10% high at the top and 5% low at 1 MHz, the −3 dB points move down to 50 MHz on CH1
  and 44 MHz on CH2 (the lowest range of each). Swapping the cables does not help here: an
  error both outputs share stays hidden.
- Nothing above 59.3 MHz, no probe (cable straight into the scope), one unit.
- 5b was not tried with stock's FPGA design.

## 7. Conclusion
- **Established:** as measured, every range tested is less than 3 dB down at 51.3 MHz, and
  the lowest −3 dB point is 53.7 MHz. That agrees with FNIRSI's 50 MHz.
- **Established:** CH2 loses 0.4 to 1.0 dB more than CH1 at 50 MHz, on this unit.
- **Established:** with our design, AUTO shows broken records when the trigger level misses
  the signal, at every rate tested, and unusable ones at 5 MS/s and above.
- **NOT excluded:** a bandwidth as low as 44 MHz on CH2, from the generator's tolerance.
- **Follow-up:** let the FPGA finish and hold a record on request, so AUTO has a whole one
  to show.
