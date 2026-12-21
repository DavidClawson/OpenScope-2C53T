# Moving the level for one record

*2026-12-20, bench unit #1. Stock's FPGA design, so this is in the normal firmware.*

Yesterday AUTO stopped drawing broken traces on our own FPGA design. The normal
firmware uses stock's design, and we hadn't checked it. It had the same fault, and
now it's fixed there too. The change is
[#167](https://github.com/DavidClawson/OpenScope-2C53T/pull/167).

## What was wrong

AUTO keeps drawing when nothing triggers. When the trigger level missed the signal,
the firmware read the memory while the FPGA was still writing it, and showed pieces
from different moments joined together. This is the same 3.35 MHz sine at 125 MS/s,
in AUTO with the level above the signal, held with STOP:

| Fix off | Fix on |
|---|---|
| ![A sine torn into pieces that don't line up](../screenshots/scope-auto-stock-before.png) | ![A clean sine on both channels](../screenshots/scope-auto-stock-after.png) |

Counted over every rate, from saved records:

| Sample rate | Before | Now |
|---|---|---|
| 12.5 MS/s and faster | torn, in up to 12 pieces | whole |
| 5 MS/s | 41% torn | whole |
| Slower | one jump in 25 to 100% of records | whole |

That's 0 breaks in records off the level at all 18 rates. With the fix switched off,
the same check broke 12 of 12, 10 of 12 and 12 of 12 records at the three rates it tries.

## How it works now

Our design can be asked for a record. Stock's can't, so the firmware moves the trigger
level instead. After a while with no trigger, it sets the level to the middle of the
last record. The FPGA triggers on that, finishes one whole record and hands it over.
Then the firmware puts your level back.

- A real trigger at your level still comes first.
- NORMAL and SINGLE still show only real triggers.
- At 5 kS/s and below, AUTO shows the memory itself, with each channel put back in
  time order.
- `fpga autoseek off` turns it off, which is how the comparison above was made.

## What went wrong

**A stall that wasn't the FPGA.** At 500 S/s the trace sometimes stopped triggering
after a timebase change. Our first guess was the FPGA, and the first fix wrote the
level a second time. It didn't help. The real cause was in the firmware: the loop
that reads the FPGA slept for a whole record at a time, 2.1 s at that rate. Changing
the level has to stop that loop first, and gives up after 1 s. So a level or timebase
change straight after a timebase change was simply refused. This bug was older than
the AUTO work. The loop now sleeps 50 ms at most, and those changes answer in 0.05 to
0.10 s.

**One missed trigger became three.** A 2 Hz signal at 12.5 kS/s gave 3 untriggered
records in 6 s. The firmware logs the gap between records: usually about 500 ms, but
now and then 933, longer than AUTO's 793 ms wait. After one untriggered record, AUTO
switched to the short wait meant for a signal with no trigger at all, and could chain
more. It now waits for two untriggered records in a row before it does.

**A reference that wasn't clean.** The test compares AUTO with NORMAL at each rate. At
50 MS/s, stock's design sometimes breaks NORMAL records too, so that rate came out
void. The test now allows for it.

## Tested

On one scope, with stock's design: the AUTO test passes 48 of 49. The trigger suite
passed 21 of 21 on the image before the last, whose only change since was the wait
after an untriggered record. The full gate passes: 44 C tests, 26 Python suites and
every image build. Logs are in
[EXP-104](../experiments/2026-12-20-104-auto-on-stocks-design.md).

## Still open

- **50 MS/s:** some triggered records hold blocks of old data, 3 of 40 in NORMAL. It
  happens with the fix off as well, and we don't know why yet.
- **500 S/s, level on the signal:** about 1 AUTO record in 5 has a jump, with or
  without the fix. The FPGA triggers only every 2.3 s, and the memory AUTO shows in
  between can still hold part of the last record. This was the one failed check.
- **A 2 Hz signal at 12.5 kS/s** can still show one or two untriggered records in 6 s.
  The old firmware gave up after about 480 ms there and showed a torn one.
- **Other units.** Everything here comes from one scope.
