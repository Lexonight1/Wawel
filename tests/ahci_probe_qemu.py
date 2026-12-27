#!/usr/bin/env python3
"""Exercise the opt-in read-only Ring-3 AHCI probe with and without a controller."""
import argparse
import os
import selectors
import subprocess
import tempfile
import time
from qemu_board import QEMU, cpu_options

TARGETS = [
    "build/stage1.bin", "build/stage2.bin", "build/kernel.bin", "build/shell_disk.bin",
    "build/hello.elf", "build/spinner.elf", "build/pong.elf", "build/ns.elf",
    "build/fs_server.elf", "build/fs_router.elf",
]


def build(flags):
    subprocess.run(["make", f"EXTRA_CFLAGS={flags}", *TARGETS], check=True,
                   stdout=subprocess.DEVNULL)


def run_guest(image, scratch, present, cpus, kvm):
    command = [
        QEMU, "-smp", str(cpus),
        "-drive", f"format=raw,file={image},snapshot=on",
        "-display", "none", "-serial", "stdio", "-monitor", "none", "-no-reboot",
    ]
    command += cpu_options(kvm)
    if present:
        command += [
            "-device", "ich9-ahci,id=exo-ahci",
            "-drive", f"if=none,id=exo-scratch,file={scratch},format=raw,snapshot=on",
            "-device", "ide-hd,drive=exo-scratch,bus=exo-ahci.0",
        ]
    expected = b"[AHCI PROBE] PASS:" if present else b"[AHCI PROBE] NO CONTROLLER"
    output = bytearray()
    process = subprocess.Popen(command, stdin=subprocess.DEVNULL,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    try:
        selector = selectors.DefaultSelector()
        selector.register(process.stdout, selectors.EVENT_READ)
        deadline = time.monotonic() + 90
        while expected not in output or b"exo> " not in output:
            if (b"[AHCI PROBE] ERROR:" in output or b"KERNEL RING-0 EXCEPTION" in output or
                    b"FAULT CONTAINMENT" in output):
                raise RuntimeError("guest reported a failure")
            remaining = deadline - time.monotonic()
            if remaining <= 0 or process.poll() is not None:
                raise RuntimeError(f"guest did not produce {expected!r} and shell prompt")
            if selector.select(min(remaining, 0.2)):
                data = os.read(process.stdout.fileno(), 4096)
                if not data:
                    raise RuntimeError("guest serial output closed")
                output.extend(data)
        if b"[BLOCK] WARNING: EXO_ALLOW_UNINSPECTABLE_DISK enabled" not in output:
            raise RuntimeError("test-only storage override is not enabled")
        print(f"AHCI read-only probe {'present' if present else 'absent'} passed "
              f"({cpus} CPU(s))")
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
        build("-DEXO_AHCI_PROBE_TEST -DEXO_ALLOW_UNINSPECTABLE_DISK")
        with tempfile.TemporaryDirectory(prefix="exo-ahci-probe-") as directory:
            filesystem = os.path.join(directory, "fs.img")
            image = os.path.join(directory, "os.img")
            scratch = os.path.join(directory, "scratch.img")
            subprocess.run([
                "python3", "tools/mkfs_exo.py", filesystem, "ports/outbound/exo_config.h",
                "adapters/user/readme.txt", "build/hello.elf", "build/spinner.elf",
                "build/pong.elf", "build/ns.elf", "build/fs_server.elf", "build/fs_router.elf",
            ], check=True)
            subprocess.run(["python3", "tools/mkboot_image.py", image, filesystem], check=True)
            with open(scratch, "wb") as target:
                target.truncate(1024 * 1024)
            run_guest(image, scratch, False, args.cpus, args.kvm)
            run_guest(image, scratch, True, args.cpus, args.kvm)
            with open(scratch, "rb") as source:
                if source.read() != bytes(1024 * 1024):
                    raise RuntimeError("AHCI scratch image was modified")
    finally:
        build("")


if __name__ == "__main__":
    main()
