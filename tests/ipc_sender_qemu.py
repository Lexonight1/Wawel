#!/usr/bin/env python3
import os
import argparse
import subprocess
import sys
import tempfile
from qemu_board import ARCH, BUILD, built, make_image, user_toolchain


def require_build_flag(flag):
    """Stop at once unless the binaries in build/ were built with -D<flag>.

    The suites that need a test build do not build it themselves. On a normal build the
    guest boots, never starts the test program, and the run ends in a timeout that says
    nothing about why.
    """
    try:
        with open(f"{BUILD}/.cflags") as handle:
            flags = handle.read().split()
    except FileNotFoundError:
        flags = []
    if f"-D{flag}" not in flags:
        make = "make" if ARCH == "x86_64" else f"make ARCH={ARCH}"
        sys.exit(f"{BUILD}/ was not built with -D{flag}; run "
                 f"'{make} EXTRA_CFLAGS=-D{flag}' first, and '{make}' again afterwards")


def compile_user_app(name, directory):
    """Build tests/<name>_app.c into a Ring-3 program in `directory`, with the compiler,
    flags and linker the Makefile uses for the programs it builds."""
    obj = os.path.join(directory, name + ".o")
    elf = os.path.join(directory, name + ".elf")
    compiler, flags, linker, libraries = user_toolchain()
    subprocess.run([compiler, *flags, "-c", f"tests/{name}_app.c", "-o", obj], check=True)
    subprocess.run([
        *linker, "-s", "--gc-sections", "-z", "noexecstack", "-T",
        "adapters/user/user.ld", obj, *libraries, "-o", elf,
    ], check=True)
    return elf


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--privacy", action="store_true")
    parser.add_argument("--sharded", action="store_true")
    args, qemu_args = parser.parse_known_args()
    if args.privacy:
        require_build_flag("EXO_PRIVACY_TEST")
    with tempfile.TemporaryDirectory(prefix="exo-ipc-sender-") as directory:
        name = "privacy" if args.privacy else "ipc_sender"
        elf = compile_user_app(name, directory)
        filesystem = os.path.join(directory, "fs.img")
        image = os.path.join(directory, "os.img")
        subprocess.run([
            "python3", "tools/mkfs_exo.py", *(["--shards", "2"] if args.sharded else []),
            filesystem, "ports/outbound/exo_config.h",
            "adapters/user/readme.txt",
            *built("hello.elf", "spinner.elf", "pong.elf", "ns.elf", "fs_server.elf", "fs_router.elf"),
            elf,
        ], check=True)
        make_image(image, filesystem)
        subprocess.run([
            "python3", "tests/fs_router_qemu.py", "--image", image,
            "--privacy-test" if args.privacy else "--ipc-sender-test",
            "--normal-build", *(["--sharded"] if args.sharded else []), *qemu_args,
        ], check=True)


if __name__ == "__main__":
    main()
