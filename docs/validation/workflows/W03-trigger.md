# W03: Trigger level, edge, mode and a single shot

**Job:** "Make the trace start where I want" and "catch one event and keep it."

| | |
|---|---|
| **Tier** | 2: a function generator (sine, then a slow square or burst) |
| **Image** | either |
| **Time** | ~15 min |

| Step | Do | Correct result | Result | Note |
|---|---|---|---|---|
| 1 | 200 Hz sine, 2 Vpp on CH1, `500mV`, `H:1ms` (`643mV`, `H:1.28ms` on images before 2026-12-29); **Trigger >** (TRIGGER) | The trigger menu: Mode · Slope (`CH1 ^`) · Level (lit) · < Back; a dense dotted level line on CH1 | | |
| 2 | UP ×4, then DOWN ×8 | The line moves, the trigger point (▼) follows the crossing, and the trace stays stable while the level is inside the signal | | |
| 3 | Level above the top of the signal, mode **Auto** | The trace keeps updating (untriggered, may drift); the top bar says `Auto` | | |
| 4 | Same level, **Mode** (MOVE) → Normal | The trace holds the last triggered capture; the top bar says `Wait` | | |
| 5 | **Level** (TRIGGER) | Popup `Level 50%: code …`; the line jumps to the middle of the signal and the triggered trace resumes | | |
| 6 | **Slope** (SELECT): `CH1 ^`, then `CH1 v` | The trace at the ▼ goes up through the level, then down; the top bar shows `1^` / `1v` | | |
| 6b | Same signal on CH2 too; **Slope** to `CH2 ^`, then unplug CH1 | The top bar shows `2^`; the trace stays triggered with CH1 unplugged. Turn CH2 off (CH2 twice): the trigger moves back to `1^` | | |
| 7 | **< Back**, then **Arrows** (MOVE) twice to `Position`, LEFT/RIGHT | The trigger point moves horizontally; the waveform follows | | |
| 8 | Trigger menu → **Mode** → Single; generator to a 1 Hz square | `Ready`, then one capture and `Done`; it holds | | |
| 9 | OK | Popup `SINGLE: armed`, `Ready`, and the next event is captured (**F32**, fixed in slice 2) | | |
| 10 | OK (STOP) in Normal with a live signal; change the signal; press UP | The stopped trace does not change (**F06**) | | |

**Known limits:**
- The FPGA fires on either edge; Rising/Falling is applied by the MCU (EXP-55, EXP-73).
- Triggered updates are ~3–4/s (EXP-72).
