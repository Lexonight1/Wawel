#!/usr/bin/env python3
import os
import subprocess
import sys
import tempfile

from qemu_board import built, make_image
from ipc_sender_qemu import compile_user_app, require_build_flag


def main():
    require_build_flag("EXO_FS_CRASH_TEST")
    with tempfile.TemporaryDirectory(prefix="exo-crash-") as directory:
        app = compile_user_app("crash", directory)
        filesystem = os.path.join(directory, "fs.img")
        image = os.path.join(directory, "os.img")
        subprocess.run([
            "python3", "tools/mkfs_exo.py", "--shards", "2",
            # Only what the test uses: six of the usual eight files hash to shard 1,
            # which would leave no room there for crash.elf.
            filesystem, "ports/outbound/exo_config.h", "adapters/user/readme.txt",
            *built("ns.elf", "fs_server.elf", "fs_router.elf"), app,
        ], check=True)
        make_image(image, filesystem)
        subprocess.run([
            "python3", "tests/fs_router_qemu.py", "--image", image,
            "--normal-build", "--worker-crash-test", *sys.argv[1:],
        ], check=True)


if __name__ == "__main__":
    main()
