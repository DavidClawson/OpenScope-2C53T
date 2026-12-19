# EXP-100: plain builds lost USB CDC because the pull-up went on before the scheduler

- **Date:** 2026-12-16
- **Unit:** bench unit #1, Linux host (xhci, through a hub)
- **Build:** `make guest` (plain) at 283be60 with 57fb743 reverted, with and without one change
- **Status:** CONFIRMED (15 boots, 7 down vs 8 up, one variable)

## 1. Problem

Since 2026-07-20, every non-coldtrace image on unit #1 has booted fine but never enumerated as USB CDC. The host logs `Device not responding to setup address … error -71`. Komzpa saw the same on a second unit (PR #13, plain `make` build). The project's notes rule out the toolchain, flash path, cable, port, PHY and temperature, and record a 5/5 correlation with build type (coldtrace up, others down) with no mechanism. EXP-99 gave a lead: the "after" image of #128 kept CDC on a meter boot, where the "before" image lost it. Why do plain builds lose CDC?

## 2. Hypothesis

`usb_debug_init()` runs early in `main()` and ends with `usbd_connect()`, which turns on the D+ pull-up, so the host starts enumerating at once. The USB IRQ runs at priority 6. From the first FreeRTOS call in `main()` until `vTaskStartScheduler()`, BASEPRI sits at `configMAX_SYSCALL_INTERRUPT_PRIORITY` (5), which masks it. Plain builds do slow work in that stretch:
- a meter boot ran `fpga_set_meter_mode()` and waited out a 3 s wake timeout (#128);
- a scope boot runs `fpga_scope_reinit()`, which sends ~20 polled USART frames.

Coldtrace builds skip both: their scope entry returns at once, and their meter entry was already deferred. Every SETUP the host sends in that stretch goes unanswered.
- **If true:** moving `usbd_connect()` into the USB task, which runs only after the scheduler starts, brings CDC up on both boot paths of an image that otherwise fails, with nothing else changed.
- **If false:** that image still fails, or fails on one path.

## 3. Procedure

**Images:**

| name | code | USB connect |
|---|---|---|
| `plain_pre128.bin` | 283be60 minus 57fb743 | in `usb_debug_init()`, as shipped |
| `plain_pre128_defer.bin` | the same | first lines of `vUsbDebugTask` |

The images differ only in where `usbd_connect()` is called. `usbd_core_init()` does not enable the pull-up; only `usb_connect()` clears `cfg.puo`. Both were built serially (`make guest` cleans first and races under `-j`), with 4 warnings each, and `--check-bin` passed on both. The disassembly shows both still call `fpga_set_meter_mode` from `main()`, so both slow stretches are present.

**Boots:** pinhole resets about 20 s apart, Startup set to Meter or Scope (in Settings on the unit while CDC was down; by `mode startup` while it was up). Each boot was read from the kernel log (`journalctl -kf`), not from the port's presence alone. A boot counts as up only on `New USB device found … 2e3c:5740` and `ttyACM0: USB ACM device`. For the up image the shell was also queried (`version`, `mode`).

## 4. Control

- **Negative control:** `plain_pre128.bin` on the same unit, host, hub and cable, in the same session, on both boot paths. It must fail; if it had enumerated, the test could not have seen a change.
- **The first Scope phase was void.** The log held three failed boots about 22 s apart, all before the Startup change, and nothing after it: the resets had been miscounted. It was rerun with the kernel log followed live.

## 5. Results

| image | boot | boots | kernel log |
|---|---|---|---|
| connect in `usb_debug_init` | Meter | 4 (install reboot + 3 resets) | 4 × `unable to enumerate USB device`, each after 4 tries and a port power cycle |
| connect in `usb_debug_init` | Scope | 3 | 3 × `unable to enumerate USB device` |
| connect in the USB task | Scope | 4 (IAP reboot + 3 resets) | 4 × `ttyACM0: USB ACM device`, first attempt, ~5–6 s after the reset |
| connect in the USB task | Meter | 4 | 4 × `ttyACM0: USB ACM device`, first attempt, ~10 s after the reset |

**7 of 7 down against 8 of 8 up**, with one call moved. The meter boots take longer to appear because the 3 s wait is still in this image. The host now waits for it instead of giving up.

**Supporting results from the same session:**
- HEAD with #128's fix (early connect, no meter wait): Meter boots 4/4 up (EXP-99, install reboot plus 3 resets).
- HEAD with this change, plain and coldtrace: both re-enumerated on their install reboot.
- The gate is green (34/34, 23/23, 334 tests, warnings 4/7/7).

## 6. Blind spots

- **One host.** Linux xhci through a hub, which retries 4 times and power-cycles the port before giving up. Windows and macOS have their own enumeration timeouts. Komzpa's failure fits the mechanism, but nobody has booted a fixed image on his setup.
- **The stretch was not timed.** How long each boot path holds BASEPRI, and how long this host waits, were not measured. The result is a cause, not a threshold. A coldtrace image might also have a stretch close to the limit on a slower host; with the connect deferred, the length no longer matters.
- **HEAD with #128's fix still connects early on a scope boot.** That combination was not booted. By this mechanism it would fail, since `fpga_scope_reinit()` still runs before the scheduler. It is moot with this change in.
- **The July "one working enumeration"** (a Mac-built image, 2026-06-13) is not explained. What that image ran before the scheduler was not checked.
- **Later visibility is the cost.** The device now appears about 5–6 s after a reset on a plain scope boot, about 10 s on a meter boot of the unfixed image. Nothing on the host side depends on it appearing earlier; `cdc_flash.py` waits up to 30 s.

## 7. Conclusion

**Established:** plain builds lost USB CDC because the D+ pull-up was enabled while the USB IRQ was masked before the scheduler started, and both of their boot paths do slow work in that stretch. Enabling the pull-up from the USB task instead fixes it on both paths: 8/8 up against 7/7 down, one variable. The July thermal, reset-type and build-type theories in the project notes are superseded. Build type was a proxy for how much runs before the scheduler.

**Not established:** behaviour on other hosts, and the timing margin.
