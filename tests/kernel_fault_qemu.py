#!/usr/bin/env python3
"""Check that a kernel-mode fault taken with the kernel lock held is reported, not hung on.

Builds with -DEXO_KERNEL_FAULT_TEST, which makes the first syscall write to an unmapped
kernel address, boots, expects the fault report on the serial console, and restores the
normal build.
"""
import argparse
import os
import selectors
import subprocess
import time
from qemu_board import QEMU, cpu_options

FLAG = "-DEXO_KERNEL_FAULT_TEST"
EXPECTED = (b"*** KERNEL RING-0 EXCEPTION ***", b"Page Fault (#PF)",
            b"address=0xFFFF900000000000", b"System halted.")


def build(flags):
    command = ["make", "build/os.img"] if not flags else ["make", f"EXTRA_CFLAGS={flags}",
                                                           "build/os.img"]
    subprocess.run(command, check=True, stdout=subprocess.DEVNULL)


def run_guest(cpus, kvm):
    command = [
        QEMU, "-smp", str(cpus),
        "-drive", "format=raw,file=build/os.img,snapshot=on",
        "-display", "none", "-serial", "stdio", "-monitor", "none", "-no-reboot",
    ]
    command += cpu_options(kvm)
    output = bytearray()
    process = subprocess.Popen(command, stdin=subprocess.DEVNULL,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    try:
        selector = selectors.DefaultSelector()
        selector.register(process.stdout, selectors.EVENT_READ)
        deadline = time.monotonic() + 20
        while not all(text in output for text in EXPECTED):
            if b"exo> " in output:
                raise RuntimeError("guest reached the shell; the test fault did not happen")
            remaining = deadline - time.monotonic()
            if remaining <= 0 or process.poll() is not None:
                missing = [text.decode() for text in EXPECTED if text not in output]
                raise RuntimeError(f"kernel fault was not reported; missing {missing}")
            if selector.select(min(remaining, 0.2)):
                data = os.read(process.stdout.fileno(), 4096)
                if not data:
                    raise RuntimeError("guest serial output closed")
                output.extend(data)
        print(f"Kernel fault with the kernel lock held was reported ({cpus} CPU(s))")
    except Exception:
        print(output.decode(errors="replace"))
        raise
    finally:
        process.terminate()
        process.wait(timeout=10)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cpus", type=int, default=1)
    parser.add_argument("--kvm", action="store_true")
    args = parser.parse_args()
    if args.cpus < 1:
        parser.error("--cpus must be positive")
    try:
        build(FLAG)
        run_guest(args.cpus, args.kvm)
    finally:
        build("")


if __name__ == "__main__":
    main()
