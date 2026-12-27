#!/usr/bin/env python3
"""Verify kernel AHCI discovery while booting from IDE."""
import argparse
import os
from pathlib import Path
import re
import selectors
import shutil
import subprocess
import tempfile
import time
from qemu_board import QEMU, cpu_options


def run_guest(image, scratch, mode, cpus, kvm, msi_test):
    command = [
        QEMU, "-smp", str(cpus),
        "-drive", f"format=raw,file={image},if=ide,snapshot=on",
        "-display", "none", "-serial", "stdio", "-monitor", "none", "-no-reboot",
    ]
    command += cpu_options(kvm)
    if mode != "absent":
        if mode == "bridge":
            command += ["-device", "pci-bridge,id=bridge,chassis_nr=1",
                        "-device", "ich9-ahci,id=ahci,bus=bridge"]
        else:
            command += ["-device", "ich9-ahci,id=ahci"]
        if mode != "empty":
            command += ["-drive", f"if=none,id=scratch,file={scratch},format=raw,snapshot=on",
                        "-device", "ide-hd,drive=scratch,bus=ahci.0"]
    output = bytearray()
    process = subprocess.Popen(command, stdin=subprocess.DEVNULL,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    try:
        with selectors.DefaultSelector() as selector:
            selector.register(process.stdout, selectors.EVENT_READ)
            deadline = time.monotonic() + 90
            final = b"exo> "
            while final not in output or (msi_test and b"[AHCI MSI TEST] PASS" not in output):
                if b"KERNEL RING-0 EXCEPTION" in output or b"FAULT CONTAINMENT" in output:
                    raise RuntimeError("guest reported a fault")
                if msi_test and (b"[AHCI MSI TEST] FAIL" in output or
                                 b"[AHCI MSI TEST] Could not start." in output):
                    raise RuntimeError("AHCI MSI test failed")
                remaining = deadline - time.monotonic()
                if remaining <= 0 or process.poll() is not None:
                    raise RuntimeError("guest did not reach the shell")
                if selector.select(min(remaining, 0.2)):
                    chunk = os.read(process.stdout.fileno(), 4096)
                    if not chunk:
                        raise RuntimeError("guest serial output closed")
                    output.extend(chunk)
        if mode == "absent":
            if b"[AHCI] No controller detected." not in output:
                raise RuntimeError("missing no-controller result")
        else:
            match = re.search(rb"\[AHCI\] bdf=0x([0-9A-F]+) version=0x([0-9A-F]+) "
                              rb"cap=0x([0-9A-F]+) slots=0x([0-9A-F]+) "
                              rb"pi=0x([0-9A-F]+)", output)
            if not match or int(match[2], 16) == 0 or int(match[4], 16) != 32:
                raise RuntimeError("missing or unexpected controller information")
            if mode == "bridge" and int(match[1], 16) < 0x100:
                raise RuntimeError("controller was not discovered behind the PCI bridge")
            if b"[AHCI] MSI capability offset=" not in output:
                raise RuntimeError("MSI capability was not discovered")
            if mode != "empty":
                port = re.search(rb"\[AHCI\] port=0x0+ ssts=0x([0-9A-F]+)", output)
                status = int(port[1], 16) if port else 0
                if (status & 0xF) != 3 or ((status >> 8) & 0xF) != 1:
                    raise RuntimeError("missing active SATA port 0")
            if b"[AHCI] Controller discovery complete." not in output:
                raise RuntimeError("controller probe did not complete")
            if mode in ("direct", "bridge") and b"[AHCI] Polled DMA disk registered." not in output:
                raise RuntimeError("active AHCI disk was not registered")
        print(f"Kernel AHCI probe {mode} passed ({cpus} CPU(s))")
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
    parser.add_argument("--msi-test", action="store_true")
    args = parser.parse_args()
    if args.cpus < 1:
        parser.error("--cpus must be positive")
    with tempfile.TemporaryDirectory(prefix="exo-ahci-kernel-") as directory:
        image = Path(directory) / "boot.img"
        scratch = Path(directory) / "scratch.img"
        shutil.copyfile("build/os.img", image)
        original = image.read_bytes()
        scratch.write_bytes(bytes(1024 * 1024))
        modes = ("direct", "bridge") if args.msi_test else ("absent", "empty", "direct", "bridge")
        for mode in modes:
            run_guest(image, scratch, mode, args.cpus, args.kvm, args.msi_test)
            if image.read_bytes() != original or scratch.read_bytes() != bytes(1024 * 1024):
                raise RuntimeError("snapshot-backed test image was modified")


if __name__ == "__main__":
    main()
