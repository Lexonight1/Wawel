#!/usr/bin/env python3
"""A program cannot end the servers the others depend on by what it sends them.

tests/server_attack_app.c is an ordinary program, run from the shell. It tells the name
server the IDs of capabilities the name server already owns, as if each were a request,
and sends the filesystem router and the filesystem worker a request in a frame it gave
without the right to pass it on. The suite requires the kernel to deliver none of the
first, the three servers to be there afterwards, and the shell to list, read and run as
before."""
import os
import subprocess
import sys
import tempfile

from qemu_board import built, make_image
from ipc_sender_qemu import compile_user_app


def main():
    with tempfile.TemporaryDirectory(prefix="exo-server-attack-") as directory:
        program = compile_user_app("server_attack", directory)
        filesystem = os.path.join(directory, "fs.img")
        image = os.path.join(directory, "os.img")
        subprocess.run([
            "python3", "tools/mkfs_exo.py", filesystem, "ports/outbound/exo_config.h",
            "adapters/user/readme.txt", *built("hello.elf", "ns.elf", "fs_server.elf", "fs_router.elf"), program,
        ], check=True)
        make_image(image, filesystem)
        subprocess.run([
            "python3", "tests/fs_router_qemu.py", "--image", image,
            "--normal-build", "--server-attack-test", *sys.argv[1:],
        ], check=True)


if __name__ == "__main__":
    main()
