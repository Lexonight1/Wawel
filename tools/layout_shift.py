#!/usr/bin/env python3
"""Where two kernels' functions lie: how far each moved from the first to the second.

    python3 tools/layout_shift.py <older kernel.elf> <newer kernel.elf>

One line where the shift changes, with the first function that has it, so a kernel whose
code all moved together is a line or two. A function's speed depends on where it lies
against the 16- and 64-byte boundaries of the CPU's fetch and its caches, so code that
moved by anything but a multiple of 64 can cost a syscall a few percent with no line of
it changed. Run it before a comparison against
main is believed, and before a layout fix is measured: it also shows a kernel that was
not relinked.

It reads the symbol tables with nm. A function that is in only one of the two kernels is
left out; of several static functions with one name, the n-th of each is compared.
"""
import subprocess
import sys


def functions(path):
    """The kernel's text symbols, by address: (address, name)."""
    listing = subprocess.run(["nm", "-n", path], capture_output=True, text=True, check=True).stdout
    fields = (line.split() for line in listing.splitlines())
    return [(int(address, 16), name) for address, kind, name in
            (entry for entry in fields if len(entry) == 3)
            if kind in "tT" and not name.startswith("$")]  # $x, $d: ARM's marks, not functions


def shifts(older, newer):
    """(address in the older kernel, name, shift) for each function that is in both."""
    places = {}
    for address, name in newer:
        places.setdefault(name, []).append(address)
    seen = {}
    for address, name in older:
        nth = seen.get(name, 0)
        seen[name] = nth + 1
        if nth < len(places.get(name, [])):
            yield address, name, places[name][nth] - address


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    last = None
    for address, name, shift in shifts(functions(sys.argv[1]), functions(sys.argv[2])):
        if shift != last:
            print(f"from {address:#x} {name:36s} moved {shift:+7d}  ({shift % 16:2d} mod 16, {shift % 64:2d} mod 64)")
            last = shift
    if last is None:
        sys.exit("the two kernels have no function in common")


if __name__ == "__main__":
    main()
