# EXP-106 — missing ADC codes at 125 MS/s, and lost register writes

- **Date:** written 2026-12-23, run 2026-12-29
- **Unit:** bench unit #1
- **Build:** `make guest-ownfpga-coldtrace` (our own FPGA design)
- **Status:** codes: three CH2 codes nearly missing at 125 MS/s (hypothesis 1 true, with a caveat); writes: none lost (hypothesis 2 true)

## 1. Problem
[hantek2xx2-fw](https://github.com/anarsoul/hantek2xx2-fw) found two faults on a
Hantek scope with the same ADC family as ours
([#173](https://github.com/DavidClawson/OpenScope-2C53T/issues/173)):

1. At 125 MS/s, above the ADC's rated 100 MS/s, some codes almost never come, which
   puts small spikes on a flat line.
2. Its FPGA misses one register write in 200 to 500.

Our scope could have both without showing it. EXP-101's recordings hint at the first:
CH2 code `0x7C` came 3 times, its neighbours 32 and 34 times.

## 2. Hypothesis
1. **Codes:** some codes come under 0.3 times as often as their neighbours at 125 MS/s
   and normally at 12.5 MS/s. Falsifier: no such code, or the same ones at both rates.
2. **Writes:** none is lost. Falsifier: one register that still reads wrong when it is
   read a second time.

## 3. Procedure
JDS6600 CH1 to CH1 and CH2 to CH2, for part 1 only. Nobody touches the buttons.

```bash
python3 scripts/adc_codes_bench.py --out codes.json
python3 scripts/adc_codes_bench.py --out codes2.json    # again: do the same codes come back?
python3 scripts/reg_write_bench.py
```

**Part 1:** a 12 V triangle on range 7 goes past both ends of the screen, so it passes
through every code at an even speed. Codes `0x20` to `0xFB` are judged. If a code
is missing, swap the two cables at the scope and run it again: a fault of the converter
stays with the channel.

**Part 2:** new values go to the trigger level (`08`), the trigger position (`0B`) and the
record format (`0A`), and our FPGA design reports them back. 12,000 writes go out as raw
commands and 400 through the firmware's own level function.

Both scripts stop if the FPGA isn't running our design (`0E` → `C3 0E`).

## 4. Control

| control | expected | measured | passed? |
|---|---|---|---|
| 1: same signal at 12.5 MS/s | every code judged | 220/220 both channels, none missing (run 4 onwards) | yes |
| 2: about 2% of raw writes and 5% of firmware writes left out | every one noticed | 80/80 raw, 23/23 firmware | yes |

Without hardware (`--selftest`):
- **Codes:** 4 planted missing codes found, and only those, in 20 of 20 simulated runs;
  nothing found in 20 clean ones.
- **Writes:** simulated losses of 1 in 300 are counted; bad readings are not mistaken for
  losses; an omission nobody noticed voids the run.

## 5. Results
Image `5-pr148-ownfpga.bin` (#148 + main, our design, `0E` → `C3 0E`), unit #1.

**Two changes to part 1 during the session**, both to the coverage precondition, not to the
pass rule (0.3 of the neighbours, fixed before the first run):
- **Range 7 → 5.** On range 7, 12 Vpp covers only about 135 codes and CH1 sits low (codes 28-163),
  so the first run was VOID. A 4-record probe: range 6 reached 210/220 codes on CH1, range 5
  220/220 on both. `adc_codes_bench.py` now uses range 5.
- **60 → 150 records** (`--records 150`). At range 5, 60 records gave about 90 readings a code and
  left ~30 codes unjudged (runs 2 and 3 VOID).

| Run | Setup | judged | missing at 125 MS/s | at 12.5 MS/s |
|---|---|---|---|---|
| 1 | range 7, 60 rec | 131-161 | VOID | VOID |
| 2 | range 5, 60 rec | ~190 | VOID (CH2 `0x38` `0x6C` `0x78`) | VOID, none |
| 3 | range 5, 60 rec | ~190 | VOID (CH2 `0x38` `0x57` `0x6C`) | VOID, none |
| 4 | range 5, 150 rec | 220 all | **CH2 `0x38` x0.24, `0x6C` x0.07, `0x78` x0.27**; CH1 none | none |
| 5 | same, **cables swapped** | 220 all | **CH2 `0x38` x0.28, `0x6C` x0.09, `0x78` x0.24**; CH1 `0x2F` `0x53` `0x93` (x0.24-0.30) | none |

The three codes stay with the scope's CH2 when the generator's channels are swapped, so they are
the scope's. CH1's flagged codes are different in every run and sit at the 0.3 line: noise.

**Caveat:** the same three CH2 codes are already narrow at 12.5 MS/s, just above the line:

| CH2 code | 125 MS/s (runs 2-5) | 12.5 MS/s (runs 2-5) |
|---|---|---|
| `0x38` | 0.19-0.28 | 0.68-0.82 |
| `0x6C` | 0.06-0.09 | 0.56-0.57 |
| `0x78` | 0.16-0.35 | 0.61-0.75 |
| `0x7C` (EXP-101's hint) | 0.56-0.75 | 0.68-0.82 |

So it is one converter's uneven code widths, made much worse by the overclock, rather than codes
that only fail at speed. `0x7C` is weak but not missing.

**Part 2:** raw 11,920 writes, 0 lost, 0 bad readings, 80 of 80 omissions noticed: fewer than 1
in 3,973 lost (95%). Firmware 377 writes, 0 lost, 23 of 23 noticed: fewer than 1 in 125.

Logs and JSON: `local/bench/2026-12-28/codes*.json`, `regwrite.log` (private repo).

## 6. Blind spots
- A code that comes a bit too rarely (over 0.3 times) isn't reported; the counts are in
  the JSON file.
- Several missing codes next to each other lower the yardstick they are measured against,
  and could hide.
- The sample rate (`01`), trigger source (`06`) and edge (`09`) registers can't be read
  back, so they are not tested. They are sent the same way.
- Part 2 says nothing about stock's FPGA design, which doesn't report its registers.

## 7. Conclusion
**CH2's converter nearly skips codes `0x38`, `0x6C` and `0x78` at 125 MS/s** (7-28% of their
neighbours), on unit #1, and the cable swap puts it in the scope. The same codes are already
narrow at 12.5 MS/s (56-82%). CH1 has no code that misses in two runs. On a flat line at 125 MS/s
this shows as small steps on CH2, as on the Hantek; it is one code in 85, not a broken channel.

**No register writes are lost** in our design (none in 12,297, with every deliberate omission
caught). The Hantek's 1-in-200-500 fault is not here.

Not established: any unit but #1; whether this is the converter or the capture timing in our
FPGA design (stock's design can't run at 125 MS/s, so it can't be compared); a fix.
