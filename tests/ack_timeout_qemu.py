#!/usr/bin/env python3
"""Check that a Ring-3 deadline lasts as long as it says.

Boots an image whose shell is replaced by spinner.elf, which never returns the
capability handshake. The shell loader must give up after its 5-second deadline
(SHELL_ACK_TIMEOUT_MS), which it measures with SYS_TICKS, and say so.
"""
import argparse
import os
import selectors
import shutil
import subprocess
import tempfile
import time
from qemu_board import QEMU, cpu_options
from mkfs_exo import parse_layout  # found through qemu_board

STARTED = b"Starting shell.elf"
TIMED_OUT = b"shell.elf capability ACK timed out!"
EXPECTED_SECONDS = 5.0
TOLERANCE = (0.97, 1.20)  # never early; late by at most what a busy host adds
SHELL_SLOT_BYTES = parse_layout("ports/outbound/exo_config.h")["SHELL_DISK_SECTORS"] * 512


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cpus", type=int, default=1)
    parser.add_argument("--kvm", action="store_true")
    args = parser.parse_args()

    with tempfile.TemporaryDirectory(prefix="exo-ack-timeout-") as directory:
        mute_shell = os.path.join(directory, "shell.bin")
        image = os.path.join(directory, "os.img")
        shutil.copyfile("build/spinner.elf", mute_shell)
        os.truncate(mute_shell, SHELL_SLOT_BYTES)
        subprocess.run(["python3", "tools/mkboot_image.py", image, "build/fs.img",
                        "--shell", mute_shell], check=True)
        command = [QEMU, "-smp", str(args.cpus),
                   "-drive", f"format=raw,file={image},snapshot=on",
                   "-display", "none", "-serial", "stdio", "-monitor", "none", "-no-reboot"]
        command += cpu_options(args.kvm)
        output, started, timed_out = bytearray(), None, None
        process = subprocess.Popen(command, stdin=subprocess.DEVNULL,
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        try:
            selector = selectors.DefaultSelector()
            selector.register(process.stdout, selectors.EVENT_READ)
            deadline = time.monotonic() + 30
            while timed_out is None:
                if time.monotonic() > deadline or process.poll() is not None:
                    raise RuntimeError("the shell loader never reported the ACK timeout")
                if selector.select(0.01):
                    output.extend(os.read(process.stdout.fileno(), 4096))
                now = time.monotonic()
                if started is None and STARTED in output:
                    started = now
                if started is not None and TIMED_OUT in output:
                    timed_out = now
            elapsed = timed_out - started
            print(f"driver gave up after {elapsed:.2f}s on the host for {EXPECTED_SECONDS:.0f}s in the guest")
            if not TOLERANCE[0] <= elapsed / EXPECTED_SECONDS <= TOLERANCE[1]:
                raise RuntimeError(f"timeout took {elapsed:.2f}s, outside "
                                   f"{TOLERANCE[0]}-{TOLERANCE[1]} of {EXPECTED_SECONDS}s")
            print(f"Ring-3 deadline agrees with the host ({args.cpus} CPU(s), "
                  f"{'KVM' if args.kvm else 'TCG'})")
        except Exception:
            print(output.decode(errors="replace"))
            raise
        finally:
            process.kill()
            process.wait(timeout=10)


if __name__ == "__main__":
    main()
