# v0.6.0-rc1 bench regression, unit #1, 2026-12-16

The pre-release for UI feedback round 1 (#146), tag `v0.6.0-rc1` = `308446b`.

- Built from a local merge of `main` (after #145) and #144 before #144 merged; `git diff` of
  that tree against `main` after the merge was empty, so the released scope image is the
  file this regression ran on (`SHA256SUMS`, checked after upload).
- `scripts/bench_regression.py`, Build Dec 16 2026 12:32:41: **GREEN 3/3**. Trigger PASS
  (352 s), mask 10/10 (109 s), coupling 17/17 (173 s).
- Panel checked by eye after the run: Split view, scope menus, meter, siggen, settings.
- `coldtrace-meter` (Build Dec 16 2026 12:48:17, same commit): boot, DC V -0.0007 V with the
  leads open (30 updates), mode switch to scope and back. Not regression-tested.
- The caldump image was not rebuilt; the release points at v0.5.0's.
