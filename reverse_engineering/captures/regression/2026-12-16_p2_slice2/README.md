# 2026-12-16 — softkey UI P2 (scope, slice 2) on unit #1

Images: `guest-coldtrace` from branch `feat/scope-softkeys-p2s2`, installed with
`cdc_flash.py` (each image and the one it replaced passed
`test_ramfunc_isolated.py --check-bin`). Bench: JDS6600 CH1 → scope CH1, JDS CH2 →
scope CH2. The scripted run used Build Dec 16 2026 09:12:23; the source-follow run
and the screenshots, the next image (the same code plus `running=` in `ui dump`);
the regression, the final image (mask key cycle Teach → Stop → On → Off).

## Scripted run: 9/9 (`slice2_bench.py`, log `slice2_bench.txt`)

Reads `ui dump` (`trig_state=`, `trig_src=`, `trig_src_reg=`) and the frame
generation (`spi3 frame gen=`), which moves only when a record is committed.

| Check | Result |
|---|---|
| AUTO, no signal | `auto` |
| AUTO, CH1 sine, level 0 | `trigd` |
| NORMAL, level above the signal | `wait` |
| NORMAL, Trigger → Level (50%) | `trigd` |
| STOP holds the record (F06, fixed by `279b81c`) | gen 7498 → 7498 over 3 s stopped; 7510 → 7530 running |
| SINGLE: armed, signal, held, OK with no signal, signal | `ready` 7720 → `done` 7722, held 7722 → OK: `ready` 7722 → `done` 7724, held |
| Source CH2 (reg 0x06 = 1): CH1 driven alone, then CH2 alone | `wait`, then `trigd` |
| Control: source CH1 with CH2 driven alone | `wait` |
| Level 50% with source CH2 | CH2 record 55..158 → code 134 (want (55+158)/2 + 28 = 134); above the signal `wait`, after 50% `trigd` |

## Source follows the channels: 3/3 (`source_follow.txt`)

Source CH2, then CH2 turned off with its own key → `trig_src=1 trig_src_reg=1`. With
CH2 off, four Slope presses keep reg 0x06 at CH1; with both on they go 1, 2, 2, 1.

## Screenshots (STOP held, CRC-verified)

`basic_full.png`, `levels_full.png`, `timing_full.png`: the three Readout presets
on a 1 kHz 2 Vpp sine (CH1) and a 250 Hz 3 Vpp square (CH2). `trigger_menu.png`:
Mode · Slope `CH1 ^` · Level (lit) · Back. The shell's `fpga scope measure` on the
same signals: CH1 Vpp 1.992 V, Vrms 0.696 V, 1.000 kHz; CH2 Vpp 2.988 V.

## Found on the bench and fixed before commit

- **Single re-armed onto a stale record.** OK with the signal already removed
  went straight back to `done`: the FPGA holds a completed record until it is read
  (EXP-53), so the first read after an arm returned one captured before it. The
  acq task now discards the first read after an arm (`acq_single_discards`).
- **"Per 1000us"** for a 1 kHz sine: the seconds formatter switched units before
  rounding. Every unit now ends where its rounded value reaches the next one; the
  host test sweeps 1 ns to 100 s and fails on the old bound.
- **Not firmware:** the CH1 duty read 47.9 % in one session and 51.9 % in the
  next, identically in the strip and the shell (the same `scope_measure_record` on
  the same buffer): the sampling phase against a 1 kHz sine at 12.5 kS/s.
- **Not firmware, a script trap:** settings are saved only on a button press at
  least 2 s after the change (`settings` says so). A cleanup that restores state
  through the shell and then presses a key within 2 s leaves the earlier state in
  flash, and the next boot came up with the trigger on CH2. Restore, wait 2.6 s,
  then press.

## Regression

## Regression: GREEN 3/3 (Build Dec 16 2026 09:46:40)

| Suite | Result | Through the new keys |
|---|---|---|
| trigger | PASS (436 s) | shell only (`fpga scope ...`) |
| mask | 10/10 | H: AUTO teaches at Stop (`measure(measure)->stop True`), the fault holds, OK releases, Mask: Stop -> On (`stop off True`) -> Off (`EMPTY`) |
| coupling | 17/17 | coupling and probe through the CHn menus |

Logs: `SUMMARY.txt`, `trigger.log`, `mask.log`, `coupling.log`, `trigger_frames.npz`.

**The run before this one was RED, and how it failed matters.** On the previous image,
mask H failed: the Mask key's stop-on-fail reset was posted as its own request just
before the teach, and the mask mailbox keeps only the newest request, so it was
overwritten. With no hold to release, H's OK press toggled the scope into STOP, and the
coupling suite that followed measured a frozen record: five DC-step criteria read a
delta of exactly 0.0 counts (12/17). One firmware defect, two red suites. The reset now
rides in the TEACH request.

`mask_standalone_bootstate.txt`: the mask suite alone, after `trig raw 2048` put
DAC1 back to its boot value (CH1 idle at 54..57): 10/10, E passes (13 records refused
as "settings changed"). Before `mask_bench` centred range 5 itself, E failed 3/3 from
that state and passed only after the trigger suite.
