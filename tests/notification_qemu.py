#!/usr/bin/env python3
import os
import subprocess
import sys
import tempfile

from qemu_board import built, make_image
from ipc_sender_qemu import compile_user_app


def main():
    with tempfile.TemporaryDirectory(prefix="exo-notify-") as directory:
        server = compile_user_app("notify_srv", directory)
        client = compile_user_app("notify_cli", directory)
        filesystem = os.path.join(directory, "fs.img")
        image = os.path.join(directory, "os.img")
        subprocess.run([
            "python3", "tools/mkfs_exo.py", filesystem, "ports/outbound/exo_config.h",
            "adapters/user/readme.txt", *built("hello.elf", "spinner.elf", "pong.elf", "ns.elf", "fs_server.elf", "fs_router.elf"), server, client,
        ], check=True)
        make_image(image, filesystem)
        subprocess.run([
            "python3", "tests/fs_router_qemu.py", "--image", image,
            "--normal-build", "--notification-test", *sys.argv[1:],
        ], check=True)


if __name__ == "__main__":
    main()
