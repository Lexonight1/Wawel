#!/usr/bin/env python3
"""Refuse built-in drivers that call anything outside the user image.

    python3 tools/check_driver_symbols.py <nm> <driver object>...

The built-in drivers are linked into the kernel and run from the part of it that tasks may
execute. A call from one of them to a function elsewhere in the kernel links without a
word and is a fault when it is made. The compiler makes such calls of its own accord:
memset() and memcpy() for a structure it clears or copies. So every symbol the driver
objects leave undefined must be defined by one of them. Exit status 1, naming the symbol
and the object, if one is not.
"""
import subprocess
import sys


def symbols(nm, option, objects):
    """{symbol: object} for what `nm option` lists in each object."""
    found = {}
    for path in objects:
        listing = subprocess.run([nm, option, path], check=True, capture_output=True, text=True).stdout
        for line in listing.splitlines():
            found.setdefault(line.split()[-1], path)
    return found


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    nm, objects = sys.argv[1], sys.argv[2:]
    if not objects:
        # A machine whose port has no driver yet. Said, so that a list emptied by mistake shows.
        print("check-driver-symbols: this kernel links no built-in driver; nothing to check")
        return
    defined = symbols(nm, "--defined-only", objects)
    outside = {name: path for name, path in symbols(nm, "--undefined-only", objects).items()
               if name not in defined}
    for name, path in sorted(outside.items()):
        print(f"ERROR: {path} calls {name}, which is not in the user image", file=sys.stderr)
    sys.exit(1 if outside else 0)


if __name__ == "__main__":
    main()
