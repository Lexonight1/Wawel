#!/usr/bin/env python3
"""CPU time is something programs hold: a program that holds one time slice runs three
copies of itself on turns it lends them, three to the first for every two to the second
and one to the third, and their counts come out 3:2:1.

Also here: a program cannot take a slice without the pool, a yield to a task that cannot
run is refused, a task nobody gave a slice to is named on the console when the machine
goes quiet and listed by `ps` with none, and it can be ended like any other."""
import os
import subprocess
import sys
import tempfile

from qemu_board import built, make_image
from ipc_sender_qemu import compile_user_app


def main():
    with tempfile.TemporaryDirectory(prefix="exo-time-") as directory:
        program = compile_user_app("time", directory)
        filesystem = os.path.join(directory, "fs.img")
        image = os.path.join(directory, "os.img")
        subprocess.run([
            "python3", "tools/mkfs_exo.py", filesystem, "ports/outbound/exo_config.h",
            "adapters/user/readme.txt", *built("hello.elf", "ns.elf", "fs_server.elf", "fs_router.elf"), program,
        ], check=True)
        make_image(image, filesystem)
        subprocess.run([
            "python3", "tests/fs_router_qemu.py", "--image", image,
            "--normal-build", "--time-test", *sys.argv[1:],
        ], check=True)


if __name__ == "__main__":
    main()
