#!/usr/bin/env python3
"""A program cannot turn its segment registers and flags against the kernel (tests/segment_app.c).

On the PC the kernel finds the number of the CPU it runs on behind GS, a register any
program may load, and its copies rely on flags any program may set. The program calls the
kernel with all of them set against it, and runs through several ticks so. The system must
know it for the task it is, print what it prints the right way round, and serve the shell
afterwards on every CPU.

    python3 tests/segment_qemu.py --cpus 4 --kvm        (the PC; also with ARCH=x86_32)
"""
import os
import subprocess
import sys
import tempfile

from qemu_board import PC, built, make_image
from ipc_sender_qemu import compile_user_app


def main():
    if not PC:
        sys.exit("segment registers are a PC's: run it with ARCH=x86_64 or ARCH=x86_32")
    with tempfile.TemporaryDirectory(prefix="exo-segment-") as directory:
        program = compile_user_app("segment", directory)
        filesystem = os.path.join(directory, "fs.img")
        image = os.path.join(directory, "os.img")
        subprocess.run([
            "python3", "tools/mkfs_exo.py", filesystem, "ports/outbound/exo_config.h",
            "adapters/user/readme.txt", *built("hello.elf", "ns.elf", "fs_server.elf", "fs_router.elf"), program,
        ], check=True)
        make_image(image, filesystem)
        subprocess.run([
            "python3", "tests/fs_router_qemu.py", "--image", image,
            "--normal-build", "--segment-test", *sys.argv[1:],
        ], check=True)


if __name__ == "__main__":
    main()
