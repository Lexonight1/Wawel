#!/usr/bin/env python3
"""Check the kernel clock against the host's: a delay and a timed-out wait of known length.

Builds with -DEXO_CLOCK_TEST, which makes the kernel print a line, busy-wait one second,
print a line, run a polled wait that can only end by timing out after one second, and
print a third line. The host times the gaps between the lines. Restores the normal build.
"""
import argparse
import os
import selectors
import subprocess
import time
from qemu_board import IMAGE, QEMU, cpu_options, make

MARKERS = (b"[CLOCK TEST] start", b"[CLOCK TEST] delayed", b"[CLOCK TEST] timed out")
EXPECTED_SECONDS = 1.0
TOLERANCE = (0.97, 1.20)  # never early; late by at most what a busy host adds


def build(flags):
    make(f"EXTRA_CFLAGS={flags}", IMAGE, stdout=subprocess.DEVNULL)


def run_guest(cpus, kvm):
    command = [QEMU, "-smp", str(cpus),
               "-drive", f"format=raw,file={IMAGE},snapshot=on",
               "-display", "none", "-serial", "stdio", "-monitor", "none", "-no-reboot"]
    command += cpu_options(kvm)
    output, seen = bytearray(), []
    process = subprocess.Popen(command, stdin=subprocess.DEVNULL,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    try:
        selector = selectors.DefaultSelector()
        selector.register(process.stdout, selectors.EVENT_READ)
        deadline = time.monotonic() + 30
        while len(seen) < len(MARKERS):
            if time.monotonic() > deadline or process.poll() is not None:
                raise RuntimeError(f"guest printed only {len(seen)} of {len(MARKERS)} clock test lines")
            if selector.select(0.01):
                output.extend(os.read(process.stdout.fileno(), 4096))
            while len(seen) < len(MARKERS) and MARKERS[len(seen)] in output:
                seen.append(time.monotonic())
        for name, start, end in (("delay", seen[0], seen[1]), ("timed-out wait", seen[1], seen[2])):
            elapsed = end - start
            print(f"{name}: {elapsed:.3f}s on the host for {EXPECTED_SECONDS:.0f}s in the guest")
            if not TOLERANCE[0] <= elapsed / EXPECTED_SECONDS <= TOLERANCE[1]:
                raise RuntimeError(f"{name} took {elapsed:.3f}s, outside "
                                   f"{TOLERANCE[0]}-{TOLERANCE[1]} of {EXPECTED_SECONDS}s")
        print(f"Kernel clock agrees with the host ({cpus} CPU(s), {'KVM' if kvm else 'TCG'})")
    except Exception:
        print(output.decode(errors="replace"))
        raise
    finally:
        process.kill()
        process.wait(timeout=10)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cpus", type=int, default=1)
    parser.add_argument("--kvm", action="store_true")
    args = parser.parse_args()
    try:
        build("-DEXO_CLOCK_TEST")
        run_guest(args.cpus, args.kvm)
    finally:
        build("")


if __name__ == "__main__":
    main()
