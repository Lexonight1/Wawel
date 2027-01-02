#!/usr/bin/env python3
"""A program larger than the first ones could be: an image of 320 KiB, a stack of 25 pages
and a file of 200,001 bytes that it writes, reads, changes, cuts and removes; run twice, so
that the second run finds the room and the blocks the first one had.

    python3 tests/large_qemu.py --cpus 4 --kvm        (the PC; also with ARCH=riscv_64, ARCH=arm_64)
"""
import os
import subprocess
import sys
import tempfile

from qemu_board import built, make_image
from ipc_sender_qemu import compile_user_app


def main():
    with tempfile.TemporaryDirectory(prefix="exo-large-") as directory:
        program = compile_user_app("large", directory)
        filesystem = os.path.join(directory, "fs.img")
        image = os.path.join(directory, "os.img")
        subprocess.run([
            "python3", "tools/mkfs_exo.py", filesystem, "ports/outbound/exo_config.h",
            "adapters/user/readme.txt", *built("hello.elf", "ns.elf", "fs_server.elf", "fs_router.elf"), program,
        ], check=True)
        make_image(image, filesystem)
        subprocess.run([
            "python3", "tests/fs_router_qemu.py", "--image", image,
            "--normal-build", "--large-test", *sys.argv[1:],
        ], check=True)


if __name__ == "__main__":
    main()
