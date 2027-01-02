#!/usr/bin/env python3
"""The floating-point registers are a task's own: four tasks fill them with patterns of
their own on the same CPUs and each finds its own again, and a new task finds what every
new program finds.

    python3 tests/fpu_qemu.py --cpus 4 --kvm        (the PC; also with ARCH=riscv_64, ARCH=arm_64)
"""
import os
import subprocess
import sys
import tempfile

from qemu_board import built, make_image
from ipc_sender_qemu import compile_user_app


def main():
    with tempfile.TemporaryDirectory(prefix="exo-fpu-") as directory:
        program = compile_user_app("fpu", directory)
        filesystem = os.path.join(directory, "fs.img")
        image = os.path.join(directory, "os.img")
        subprocess.run([
            "python3", "tools/mkfs_exo.py", filesystem, "ports/outbound/exo_config.h",
            "adapters/user/readme.txt", *built("hello.elf", "ns.elf", "fs_server.elf", "fs_router.elf"), program,
        ], check=True)
        make_image(image, filesystem)
        subprocess.run([
            "python3", "tests/fs_router_qemu.py", "--image", image,
            "--normal-build", "--fpu-test", *sys.argv[1:],
        ], check=True)


if __name__ == "__main__":
    main()
