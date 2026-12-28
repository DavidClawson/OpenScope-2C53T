"""Verify the EXP-107 guest. Only --cycles requests resets. No firmware upload."""
import argparse
import sys
import time
from pathlib import Path

from serial.tools import list_ports

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/openscope_host"))
from openscope.device import Device, Nak, Timeout
from openscope.link import AT32_VCP, NoDevice, SerialLink


def ports():
    return [p for p in list_ports.comports() if (p.vid, p.pid) == AT32_VCP]


class BenchLink(SerialLink):
    def reopen(self):
        # Only the outer loop may follow a reset, by serial number.
        raise NoDevice("lost the bench connection")


def fresh_pair(dev):
    end = time.monotonic() + 4
    first = None
    while time.monotonic() < end:
        try:
            a, b = dev.waveform(3)  # checks paired frame IDs
            if not a.sample_count or not b.sample_count:
                raise RuntimeError("empty capture")
            if first is None:
                first = a.frame_id
            elif first != a.frame_id:
                return first, a.frame_id
        except Nak:
            pass  # first acquisition can still be in progress
        time.sleep(0.08)
    raise RuntimeError("no fresh paired capture")


def verify(serial, expected, start):
    last = "port absent"
    while time.monotonic() - start < 18:
        matches = [p.device for p in ports() if p.serial_number == serial]
        if len(matches) > 1:
            raise RuntimeError("ambiguous device identity")
        if not matches:
            time.sleep(0.15)
            continue
        link = BenchLink(matches[0])
        verified = False
        try:
            link.open()
            link.drain()
            dev = Device(link)
            if dev.status().mode != 0:
                raise RuntimeError("select Oscilloscope first")
            reply = dev.shell("fpga design").strip()
            for role, name in enumerate(("scope", "pattern"), 1):
                if reply == f"design=openscope-{name} id={role} version=1 verified=512":
                    if expected is None or expected == name:
                        verified = True
                        return dev, name, time.monotonic() - start
            raise RuntimeError(f"expected {expected or 'a verified design'}, got {reply!r}")
        except (NoDevice, OSError, Timeout) as exc:
            last = str(exc)
        finally:
            if not verified:
                link.close()
        time.sleep(0.15)
    raise TimeoutError(f"no verified return within 18 s ({last})")


def run(port, cycles):
    ids = [p.serial_number for p in ports() if p.device == port]
    if len(ids) != 1 or not ids[0]:
        raise RuntimeError("expected one OpenScope with a USB serial number")
    dev, name, _ = verify(ids[0], "scope" if cycles else None, time.monotonic())
    try:
        print(f"Verified {name}", file=sys.stderr)
        if not cycles:
            return
        fresh_pair(dev)
        print("cycle,to_pattern_s,to_scope_s,frame_a,frame_b", flush=True)
        for cycle in range(1, cycles + 1):
            times = []
            for target in ("pattern", "scope"):
                start = time.monotonic()
                # Exactly one write. Reconnecting and verifying the target is
                # the acknowledgement. Never retry a reset on a lost reply.
                dev.link.write(f"fpga design {target}\r".encode("ascii"))
                time.sleep(0.65)
                dev.close()
                dev, _, elapsed = verify(ids[0], target, start)
                times.append(f"{elapsed:.3f}")
            print(cycle, *times, *fresh_pair(dev), sep=",", flush=True)
    finally:
        dev.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--cycles", type=int, default=0,
                        help="1 to 100 round trips, each resets twice and loses unsaved captures")
    args = parser.parse_args()
    if not 0 <= args.cycles <= 100:
        parser.error("cycles must be between 0 and 100")
    run(args.port, args.cycles)
