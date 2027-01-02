#!/usr/bin/env python3
"""Verify split BIOS reads and the copy to 1 MiB using bootable test kernels, in the CPU
mode of the machine's own (ARCH=x86_64 or ARCH=x86_32)."""
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from mkboot_image import build_image
from mkfs_exo import parse_layout
from qemu_board import ARCH, PC, QEMU, built, cpu_options

NASM = ["nasm", "-f", "bin", "-DX86_BITS=" + ARCH.rpartition("_")[2]]


def main():
    if not PC:
        sys.exit("this is about a PC's boot loader: run it with ARCH=x86_64 or ARCH=x86_32")
    stage1, stage2 = (Path(path).read_bytes() for path in built("stage1.bin", "stage2.bin"))
    layout = parse_layout("ports/outbound/exo_config.h")
    shell = bytes(layout["SHELL_DISK_SECTORS"] * 512)
    filesystem = bytes(range(16, 32)) + bytes(256 * 512 - 16)
    with tempfile.TemporaryDirectory(prefix="exo-boot-load-") as directory:
        kernel = Path(directory) / "kernel.bin"
        image = Path(directory) / "disk.img"
        for size in (512, 32768, 32769, 65536, 65537, 131072, 524288):
            subprocess.run([*NASM, f"-DTEST_BYTES={size}",
                            "tests/boot_load_test.asm", "-o", str(kernel)], check=True)
            image.write_bytes(build_image(stage1, stage2, kernel.read_bytes(), shell,
                                          filesystem, layout,
                                          boot_volume_id=bytes(range(16))))
            result = subprocess.run([
                QEMU, *cpu_options(), "-m", "32", "-smp", "1",
                "-drive", f"format=raw,file={image},snapshot=on",
                "-display", "none", "-serial", "none", "-monitor", "none",
                "-no-reboot", "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04",
            ], capture_output=True, timeout=30)
            if result.returncode != 33:
                raise RuntimeError(f"boot load failed at {size} bytes: "
                                   f"exit {result.returncode}: {result.stderr.decode()}")
            print(f"Boot load passed: {size} bytes")
        decoy = Path(directory) / "decoy.img"
        boot = build_image(stage1, stage2, kernel.read_bytes(), shell, filesystem, layout,
                           boot_volume_id=bytes(range(16)))
        image.write_bytes(boot)
        decoy.write_bytes(build_image(stage1, stage2, kernel.read_bytes(), shell,
                                      bytes(256 * 512), layout,
                                      boot_volume_id=bytes(range(16, 32))))
        result = subprocess.run([
            QEMU, *cpu_options(), "-m", "32", "-smp", "1",
            "-drive", f"id=decoy,format=raw,file={decoy},if=none,snapshot=on",
            "-device", "ide-hd,drive=decoy,bus=ide.0,bootindex=2",
            "-drive", f"id=boot,format=raw,file={image},if=none,snapshot=on",
            "-device", "ide-hd,drive=boot,bus=ide.1,bootindex=1",
            "-boot", "strict=on", "-display", "none", "-serial", "none",
            "-monitor", "none", "-no-reboot",
            "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04",
        ], capture_output=True, timeout=30)
        if result.returncode != 33:
            raise RuntimeError(f"BIOS-selected boot disk identity failed: exit {result.returncode}: "
                               f"{result.stderr.decode()}")
        print("BIOS-selected boot disk identity passed")
        failure_stage2 = Path(directory) / "stage2-failure.bin"
        subprocess.run([*NASM, "-Iadapters/boot/",
                        "-DBOOT_TEST_DEBUG_EXIT", "adapters/boot/stage2.asm",
                        "-o", str(failure_stage2)], check=True)
        subprocess.run([*NASM, "-DTEST_BYTES=512",
                        "tests/boot_load_test.asm", "-o", str(kernel)], check=True)
        image.write_bytes(build_image(stage1, failure_stage2.read_bytes(), kernel.read_bytes(),
                                      shell, filesystem, layout,
                                      boot_volume_id=bytes(range(16)))[:137 * 512])
        result = subprocess.run([
            QEMU, *cpu_options(), "-m", "32", "-smp", "1",
            "-drive", f"format=raw,file={image},snapshot=on",
            "-display", "none", "-serial", "none", "-monitor", "none", "-no-reboot",
            "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04",
        ], capture_output=True, timeout=30)
        if result.returncode != 35:
            raise RuntimeError(f"boot disk read failure was not reported: exit {result.returncode}")
        print("Boot disk read failure halted as expected")
        real_kernel, real_shell, real_filesystem = (
            Path(path).read_bytes() for path in built("kernel.bin", "shell_disk.bin", "fs.img"))
        if len(real_kernel) >= 131073:
            raise RuntimeError("real kernel is too large for the padded-kernel test")
        image.write_bytes(build_image(stage1, stage2, real_kernel.ljust(131073, b"\0"),
                                      real_shell, real_filesystem, layout))
        subprocess.run(["python3", "tests/fs_router_qemu.py", "--image", str(image),
                        "--normal-build", "--cpus", "1", "--no-apic"], check=True)
        print("Padded real kernel filesystem test passed")


if __name__ == "__main__":
    main()
