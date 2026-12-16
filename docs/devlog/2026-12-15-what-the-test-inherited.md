# What the test inherited

*2026-12-08 → 15, bench unit #1. Release v0.5.0.*

v0.5.0 is out: [release page](https://github.com/DavidClawson/OpenScope-2C53T/releases/tag/v0.5.0).
It is ten weeks and 42 merged pull requests after v0.4.1, and most of those came from other
people (the release notes have the full list). The headline is a meter that finally measures
every function, softkeys to drive it, and a scope that stopped freezing on clipped, flat and
wrong-edge inputs.

This entry is about release day itself. Three checks each caught something, and in each case
the thing they caught was state that nobody had set on purpose: a branch that had moved, a mode
that had been saved, a file that had been warned about but never changed.

## A meter graded against stock

For most of this project the meter was checked against what looked plausible. v0.5.0 is the
first release where it was checked against an answer key. @Metalaria recorded 1,310 frames from
a running *stock* unit, each one paired with the reading stock put on its own screen (#101).
Replaying our decoder against them found the bugs this release fixes: AC volts that showed `---`
for every input, resistance above 2 MΩ reading a tenth, positive milliamps shown negative.
188 of those frames now run in the host test suite (#125, #129), so the decoder can no longer
drift away from stock without a test noticing.

Then the bench, against a second DMM on every function:

- **DC volts:** 1.6127 V vs 1.611 V.
- **AC volts (JDS6600, 5 Vpp sine):** 1.735 / 1.7605 / 1.755 V at 20 Hz / 60 Hz / 1 kHz,
  against 1.734 / 1.762 / 1.761 V on the reference. v0.4.1 showed `---`.
- **Resistance:** three 1 MΩ resistors in series read 3.007 MΩ vs 3.006 MΩ. v0.4.1 showed
  about 300 kΩ.
- **Continuity:** the beep now comes from the meter chip's own beep line rather than from
  our reading of its resistance, so it sounds within about 40 ms, as stock does. In v0.4.1
  it came 0.5–1 s after the probes touched. Sliding a probe from a 1 kΩ resistor onto a
  short beeped instantly. A 47 Ω resistor, inside the chip's threshold but above ours,
  beeped and then went quiet after about a second, as designed (#102).

## Heads that moved under review

Fifteen of those pull requests had waited since the 12-08 bench session. The routine is fixed:
merge them all into a scratch tree, build every image flavour, run every host test, then merge
them for real on `main` and require that the result is *byte-identical* to the tree that passed.

The last step failed. Eighteen files differed. Five of the local copies (#99, #112, #115, #116,
#119) were at the commits I had reviewed and benched. Since then their authors had pushed the
fixes the review asked for. The gate had passed, but it had passed on what I had fetched, not on
what the contributors had actually sent.

Nothing wrong reached `main`: the identical-tree check exists for exactly this case. The fix
to the routine is one line. Before merging, fetch every PR again and compare its head with
the one GitHub reports. The review-fix commits were then merged as separate "review fixes"
merges, so the history shows both what was benched and what was finally accepted.

## The release went red

A release image is only tested if the file that ships is the file that ran. So both scope
images were installed onto unit #1 over USB from the release folder itself, their CRCs read
back, and the bench regression run on each.

The scope image passed: trigger 21/21, mask 10/10, coupling 17/17.

The meter image failed two of three suites. The trigger suite hung in its very first step,
centring the trace, and the blocked shell then failed the mask suite's first command. It
looked exactly like a firmware regression on the image about to ship.

It wasn't. The trigger mode is a saved setting, and the test harness centred the trace
*before* setting a trigger mode, so it ran in whatever mode it inherited. This time it
inherited NORMAL, left over from an earlier run, with a trigger level the test sine never
crosses. In NORMAL the scope waits for a trigger, so no new records came in. Centring waits
for new records, so it waited out its whole budget. The firmware did exactly what NORMAL is
for. An A/B on the same unit and signal: NORMAL timed out after 25 s, AUTO centred in 6.9 s.

The fix is one line: the harness now sets AUTO before it centres. A fix only counts once it
has passed from the state that failed, so the test was rerun from that state: NORMAL saved, a
soft reset, the full regression about 30 seconds after boot. It went GREEN 3/3. Both runs are
kept in `reverse_engineering/captures/regression/`, the red one included.

Why now, after months of green runs? Because this was the first time the `-meter` image went
through the regression at all. v0.4.1 shipped it unregressed, and the release notes said so.
A harness that has only ever run against one setup has never been tested against any other,
and this one depended on state it never set.

## A warning is not a fix

The last one is mine, and it is older. On 2026-09-30 @mquerostudio reported (#38) that the
bootloader archive in this repository, the file the full-restore recipe writes to a unit,
also contained unit #1's factory calibration page. Anyone who ran the recipe had our
calibration written over their own. Within two days the guide gained warnings and a "write
your own page back" step (#44). The trimmed archive went into #43, and #43 then sat unmerged.

So for 76 days, `main` carried a correct warning next to the same wrong file. The warning
made the issue feel handled: it was the visible part of the fix, and it had landed. #43
merged today. The archive is now the first `0x6000` bytes only (24,576 bytes, verified against
a never-flashed unit), and its size and hash are pinned by a test.

That was one of twelve threads of his that had sat for 65–75 days. Four merged today, and the
rest have answers. I'm sorry it took this long.

## Next

- **#41, the remote protocol over USB** (an `openscope` host tool and an MCP server). It
  changes the USB shell code that #83 has just fixed, so it gets a proper review and a bench
  run of the CDC flood test, not a conflict fix.
- **Calibration backups bound to the unit (#56).** v0.5.0 still writes a backup record that
  does not say which unit it came from. Restoring another unit's whole flash image and then
  mass-erasing would auto-restore *their* calibration on boot. The design is agreed.
- **Known issues** are in the release notes: one stale record right after RUN, a clip warning
  that misses the ADC's real top rail (227, not 255), and edge flipping around 200 kHz at
  5 MS/s.
- **Asks:** if you run v0.5.0, especially the `-meter` image, please say so in an issue,
  working or not. Every number above comes from one unit, and the most useful thing this
  release can get now is a second one.
