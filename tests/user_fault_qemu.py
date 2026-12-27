#!/usr/bin/env python3
"""A program that faults in user mode is reported and ended, and the system carries on.

The report is the line every other suite treats as a failure ("FAULT CONTAINMENT"), so
this is also the check that the line is still printed in the form they look for."""
import os
import subprocess
import sys
import tempfile

from qemu_board import built, make_image
from ipc_sender_qemu import compile_user_app


def main():
    with tempfile.TemporaryDirectory(prefix="exo-fault-") as directory:
        program = compile_user_app("fault", directory)
        filesystem = os.path.join(directory, "fs.img")
        image = os.path.join(directory, "os.img")
        subprocess.run([
            "python3", "tools/mkfs_exo.py", filesystem, "ports/outbound/exo_config.h",
            "adapters/user/readme.txt", *built("hello.elf", "ns.elf", "fs_server.elf", "fs_router.elf"), program,
        ], check=True)
        make_image(image, filesystem)
        subprocess.run([
            "python3", "tests/fs_router_qemu.py", "--image", image,
            "--normal-build", "--user-fault-test", *sys.argv[1:],
        ], check=True)


if __name__ == "__main__":
    main()
