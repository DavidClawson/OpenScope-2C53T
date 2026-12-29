# EXP-106 — missing ADC codes at 125 MS/s, and lost register writes

- **Date:** written 2026-12-23, not run yet
- **Unit:** bench unit #1
- **Build:** `make guest-ownfpga-coldtrace` (our own FPGA design)
- **Status:** OPEN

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
| 1: same signal at 12.5 MS/s | every code judged | | |
| 2: about 2% of raw writes and 5% of firmware writes left out | every one noticed | | |

Without hardware (`--selftest`):
- **Codes:** 4 planted missing codes found, and only those, in 20 of 20 simulated runs;
  nothing found in 20 clean ones.
- **Writes:** simulated losses of 1 in 300 are counted; bad readings are not mistaken for
  losses; an omission nobody noticed voids the run.

## 5. Results
Not run yet.

## 6. Blind spots
- A code that comes a bit too rarely (over 0.3 times) isn't reported; the counts are in
  the JSON file.
- Several missing codes next to each other lower the yardstick they are measured against,
  and could hide.
- The sample rate (`01`), trigger source (`06`) and edge (`09`) registers can't be read
  back, so they are not tested. They are sent the same way.
- Part 2 says nothing about stock's FPGA design, which doesn't report its registers.

## 7. Conclusion
Open.
