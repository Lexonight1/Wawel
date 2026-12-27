#!/usr/bin/env python3
"""Exercise boot disk selection using temporary snapshot-backed QEMU disks."""
import argparse
import os
from pathlib import Path
import selectors
import shutil
import subprocess
import tempfile
import time
from qemu_board import QEMU, cpu_options


def run_guest(disks, devices, cpus, expected, marker, override):
    command = [
        QEMU, "-smp", str(cpus), *cpu_options(),
        "-display", "none", "-serial", "stdio", "-monitor", "none", "-no-reboot",
        "-boot", "strict=on",
    ]
    for name, path in disks.items():
        command += ["-drive", f"id={name},file={path},format=raw,if=none,snapshot=on"]
    for device in devices:
        command += ["-device", device]

    output = bytearray()
    process = subprocess.Popen(command, stdin=subprocess.DEVNULL,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    try:
        with selectors.DefaultSelector() as selector:
            selector.register(process.stdout, selectors.EVENT_READ)
            deadline = time.monotonic() + 90
            while expected not in output:
                if b"KERNEL RING-0 EXCEPTION" in output or b"FAULT CONTAINMENT" in output:
                    raise RuntimeError("guest reported a fault")
                if process.poll() is not None or time.monotonic() >= deadline:
                    raise RuntimeError(f"guest did not report {expected!r}")
                if selector.select(0.2):
                    chunk = os.read(process.stdout.fileno(), 4096)
                    if not chunk:
                        raise RuntimeError("guest serial output closed")
                    output.extend(chunk)
        if marker not in output:
            raise RuntimeError(f"missing expected output {marker!r}")
        if expected != b"exo> " and b"[BLOCK] Boot disk selected." in output:
            raise RuntimeError("disk was selected despite a failed boot scan")
        warning = b"[BLOCK] WARNING: EXO_ALLOW_UNINSPECTABLE_DISK enabled"
        if (warning in output) != override:
            raise RuntimeError("unexpected unsafe override state")
    except Exception:
        print(output.decode(errors="replace"))
        raise
    finally:
        process.terminate()
        process.wait(timeout=10)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cpus", type=int, default=1)
    parser.add_argument("--override", action="store_true",
                        help="test an image built with EXO_ALLOW_UNINSPECTABLE_DISK")
    args = parser.parse_args()
    if args.cpus < 1:
        parser.error("--cpus must be positive")

    with tempfile.TemporaryDirectory(prefix="exo-boot-select-") as directory:
        root = Path(directory)
        boot = root / "boot.img"
        duplicate = root / "duplicate.img"
        scratch = root / "scratch.img"
        shutil.copyfile("build/os.img", boot)
        shutil.copyfile(boot, duplicate)
        scratch.write_bytes(bytes(2 * 1024 * 1024))
        originals = {path: path.read_bytes() for path in (boot, duplicate, scratch)}
        primary = "ide-hd,drive=boot,bus=ide.0,unit=0,bootindex=1"
        fail = b"[BLOCK] FATAL: refusing disk access."

        if args.override:
            run_guest({"boot": boot, "scratch": scratch},
                      [primary, "qemu-xhci"],
                      args.cpus, b"exo> ", b"[BLOCK] Uninspectable USB controller.", True)
            print("Explicit override boots with an uninspectable USB controller")
            modified = bytearray(boot.read_bytes())
            modified[512 + 10] ^= 0x80
            duplicate.write_bytes(modified)
            originals[duplicate] = bytes(modified)
            run_guest({"boot": boot, "other": duplicate},
                      ["ide-hd,drive=other,bus=ide.0,unit=0,bootindex=2",
                       "ide-hd,drive=boot,bus=ide.0,unit=1,bootindex=1"],
                      args.cpus, fail, b"[BLOCK] No matching boot disk.", True)
            print("Mismatched inspectable disk rejected with override")
        else:
            run_guest({"boot": boot}, [primary], args.cpus, b"exo> ",
                      b"[BLOCK] Boot disk selected.", False)
            print("Single IDE boot disk selected")
            sata = ["ich9-ahci,id=ahci", "ide-hd,drive=boot,bus=ahci.0,bootindex=1"]
            run_guest({"boot": boot}, sata, args.cpus, b"exo> ",
                      b"[AHCI] Polled DMA disk registered.", False)
            print("Single AHCI boot disk selected")
            run_guest({"boot": boot, "scratch": scratch},
                      sata + ["ide-hd,drive=scratch,bus=ide.0,unit=0,bootindex=2"],
                      args.cpus, b"exo> ", b"[AHCI] Polled DMA disk registered.", False)
            print("AHCI boot disk selected over blank IDE disk")
            run_guest({"boot": boot, "scratch": scratch},
                      [primary, "ich9-ahci,id=ahci", "ide-hd,drive=scratch,bus=ahci.0"],
                      args.cpus, b"exo> ", b"[AHCI] Polled DMA disk registered.", False)
            print("IDE boot disk selected over blank AHCI disk")
            run_guest({"boot": boot, "other": duplicate},
                      [primary, "ich9-ahci,id=ahci", "ide-hd,drive=other,bus=ahci.0"],
                      args.cpus, fail, b"[BLOCK] Ambiguous boot disks.", False)
            print("Cloned IDE and AHCI disks rejected")
            run_guest({"boot": boot, "other": duplicate},
                      sata + ["ide-hd,drive=other,bus=ahci.1"],
                      args.cpus, fail, b"[BLOCK] Ambiguous boot disks.", False)
            print("Cloned AHCI disks rejected")
            run_guest({"boot": boot, "other": duplicate},
                      [primary, "ide-hd,drive=other,bus=ide.0,unit=1"],
                      args.cpus, fail, b"[BLOCK] Uninspectable IDE disk.", False)
            print("Additional cloned IDE disk rejected")
            run_guest({"boot": boot, "scratch": scratch},
                      [primary, "ide-cd,drive=scratch,bus=ide.1"],
                      args.cpus, fail, b"[BLOCK] Uninspectable ATAPI device or medium.", False)
            print("Uninspectable ATAPI medium rejected")
            run_guest({"boot": boot, "scratch": scratch},
                      [primary, "nvme,drive=scratch,serial=exo-test"],
                      args.cpus, fail, b"[BLOCK] Uninspectable PCI storage controller.", False)
            print("Uninspectable NVMe controller rejected")
            run_guest({"boot": boot}, [primary, "qemu-xhci"],
                      args.cpus, fail, b"[BLOCK] Uninspectable USB controller.", False)
            print("Uninspectable USB controller rejected")
        for path, contents in originals.items():
            if path.read_bytes() != contents:
                raise RuntimeError(f"test modified snapshot-backed disk {path.name}")


if __name__ == "__main__":
    main()
