#!/usr/bin/env python3
import os
import subprocess
import sys
import tempfile

from qemu_board import built, make_image
from ipc_sender_qemu import compile_user_app


def main():
    with tempfile.TemporaryDirectory(prefix="exo-pool-") as directory:
        app = compile_user_app("pool", directory)
        filesystem = os.path.join(directory, "fs.img")
        image = os.path.join(directory, "os.img")
        subprocess.run([
            "python3", "tools/mkfs_exo.py", "--shards", "2",
            filesystem, "ports/outbound/exo_config.h", "adapters/user/readme.txt",
            *built("hello.elf", "spinner.elf", "pong.elf", "ns.elf", "fs_server.elf", "fs_router.elf"), app,
        ], check=True)
        make_image(image, filesystem)
        subprocess.run([
            "python3", "tests/fs_router_qemu.py", "--image", image,
            "--normal-build", "--sharded", "--pool-test", *sys.argv[1:],
        ], check=True)


if __name__ == "__main__":
    main()
