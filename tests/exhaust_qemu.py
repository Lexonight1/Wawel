#!/usr/bin/env python3
"""A program cannot use the system up, or keep it used up after it is ended.

tests/exhaust_app.c is an ordinary program, run from the shell. It spawns copies of
itself until the kernel refuses, sends the shell eight messages, tries five ways to make a
capability another task's that had not asked for it, and makes capabilities until the
kernel refuses. The suite requires each to have stopped at what the program was given
(the tasks the shell allowed it, one message, nothing given away, the capabilities it had
room for), the shell to list, read and run while the program holds all of it, its copies
to end with it, and a second run to get exactly what the first got."""
import os
import subprocess
import sys
import tempfile

from qemu_board import built, make_image
from ipc_sender_qemu import compile_user_app


def main():
    with tempfile.TemporaryDirectory(prefix="exo-exhaust-") as directory:
        program = compile_user_app("exhaust", directory)
        filesystem = os.path.join(directory, "fs.img")
        image = os.path.join(directory, "os.img")
        subprocess.run([
            "python3", "tools/mkfs_exo.py", filesystem, "ports/outbound/exo_config.h",
            "adapters/user/readme.txt", *built("hello.elf", "ns.elf", "fs_server.elf", "fs_router.elf"), program,
        ], check=True)
        make_image(image, filesystem)
        subprocess.run([
            "python3", "tests/fs_router_qemu.py", "--image", image,
            "--normal-build", "--exhaust-test", *sys.argv[1:],
        ], check=True)


if __name__ == "__main__":
    main()
