#!/usr/bin/env python3
"""Start a new CPU from adapters/arch/arch_template.

    python3 tools/new_arch.py <family> --chip <name> --uart <name> [--sizes 64 32]

makes adapters/arch/<family>_common and a folder for each size, with the template's
placeholders given their names: the family's, the interrupt controller's and the serial
port's, each in lower case as file names and functions have it. Every line that then says
"blank:" is something the CPU has to say, and the build stops at each until it has.
arch_template/README.md says what to do after that. Nothing that exists is overwritten.
"""
import argparse
import os
import re
import sys

ARCH = "adapters/arch"


def copy(source, destination, names):
    """Copy a folder of the template, its placeholders replaced in every line and name."""
    def named(text):
        for placeholder, name in names:
            text = text.replace(placeholder, name).replace(placeholder.upper(), name.upper())
        return text
    for directory, _, files in os.walk(source):
        target = os.path.join(destination, os.path.relpath(directory, source))
        os.makedirs(target, exist_ok=True)
        for name in files:
            with open(os.path.join(directory, name), encoding="utf-8") as template:
                text = template.read()
            with open(os.path.join(target, named(name)), "w", encoding="utf-8") as made:
                made.write(named(text))


def main():
    parser = argparse.ArgumentParser(description="Start a new CPU from the template.")
    parser.add_argument("family")
    parser.add_argument("--chip", required=True, help="the interrupt controller")
    parser.add_argument("--uart", required=True, help="the serial port")
    parser.add_argument("--sizes", nargs="+", choices=("32", "64"), default=["64"])
    options = parser.parse_args()
    for name in (options.family, options.chip, options.uart):
        if not re.fullmatch(r"[a-z][a-z0-9_]*", name):
            sys.exit(f"{name}: a name here is lower case letters, digits and underscores")
    folders = [f"{ARCH}/{options.family}_{part}" for part in ["common", *options.sizes]]
    for folder in folders:
        if os.path.exists(folder):
            sys.exit(f"{folder} exists already; nothing was made")
    names = [("newcpu", options.family), ("newchip", options.chip), ("newuart", options.uart)]
    copy(f"{ARCH}/arch_template/common", folders[0], names)
    for size, folder in zip(options.sizes, folders[1:]):
        # newcpu_size before newcpu, which it begins with.
        copy(f"{ARCH}/arch_template/size", folder,
             [("newcpu_size", f"{options.family}_{size}"), ("newbits", size), *names])
    print("Made " + ", ".join(folders))
    print(f"Next: {ARCH}/arch_template/README.md; "
          f"'make ARCH={options.family}_{options.sizes[0]}' names the first blank.")


if __name__ == "__main__":
    main()
