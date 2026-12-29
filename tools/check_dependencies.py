#!/usr/bin/env python3
"""Refuse a kernel build whose inner layers reach outward: the dependency rule of the
hexagonal layout (core/ inside, ports/ around it, adapters/ outside), which the
compiler cannot hold.

    python3 tools/check_dependencies.py <include directory> ...

Every kernel source file is compiled with the same include path, the architecture's
directory and the user programs' among it, so a file of core/ that includes a machine
header by mistake compiles. This reads the #include lines of every file under core/,
ports/ and kernel/, finds each included file the way the compiler does (beside the
including file, then in the directories given, in order: the build passes its own -I
list), follows them, and stops the build if:

  * a file of core/ includes, itself or through other headers, anything under
    ports/inbound/;
  * a file of core/, ports/ or kernel/ includes a file under adapters/, unless it is a
    port's own header including the architecture's half of that port (PORT_HALVES below);
  * a file of core/ reaches, through whatever headers, an architecture's half other than
    the two that hold constants only.

What an architecture's half includes in its turn is the architecture's own business and
is not followed: RISC-V's user_access_arch.h includes csr.h, ARM's memory_map_arch.h
includes layout.h. An #include is seen whether or not an #ifdef around it is taken, so
the rule holds for every test-flag build at once. A name that is found nowhere is a
compiler's own header (<stdint.h>) and is left alone.
"""
import os
import re
import sys

INNER = ("core/", "ports/", "kernel/")
# The one way from the inner layers to the machine: a port's header includes the half of
# that port which the architecture defines inline.
PORT_HALVES = {
    "ports/outbound/user_abi.h": "user_abi_arch.h",
    "ports/outbound/memory_map.h": "memory_map_arch.h",
    "ports/outbound/syscall_frame.h": "syscall_frame_arch.h",
    "ports/outbound/user_access.h": "user_access_arch.h",
}
# The halves a file of core/ may reach: constants only.
CORE_HALVES = {"user_abi_arch.h", "memory_map_arch.h"}
INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*["<]([^">]+)[">]', re.MULTILINE)


def inner_files():
    for layer in INNER:
        for directory, _, names in os.walk(layer):
            for name in names:
                if name.endswith((".c", ".h", ".S")):
                    yield os.path.normpath(os.path.join(directory, name))


def included(path, directories):
    """The files `path` includes, each found as the compiler finds it."""
    with open(path, encoding="utf-8") as source:
        names = INCLUDE.findall(source.read())
    for name in names:
        for directory in [os.path.dirname(path)] + directories:
            candidate = os.path.normpath(os.path.join(directory, name))
            if os.path.isfile(candidate):
                yield candidate
                break


def reached(path, graph, seen=None):
    """Every file `path` includes, directly or through inner-layer headers."""
    seen = set() if seen is None else seen
    for target in graph.get(path, ()):
        if target not in seen:
            seen.add(target)
            reached(target, graph, seen)
    return seen


def faults(directories):
    """One line for each include that breaks the rule."""
    graph = {path: list(included(path, directories)) for path in inner_files()}
    for path, targets in sorted(graph.items()):
        for target in targets:
            if target.startswith("adapters/") and PORT_HALVES.get(path) != os.path.basename(target):
                yield (f"{path} includes {target}: the inner layers reach the machine through a port, "
                       "whose header alone includes the architecture's half of it")
        if not path.startswith("core/"):
            continue
        for target in sorted(reached(path, graph)):
            if target.startswith("ports/inbound/"):
                yield f"{path} reaches {target}: core/ depends on nothing that enters the kernel"
            elif target.startswith("adapters/") and os.path.basename(target) not in CORE_HALVES:
                yield (f"{path} reaches {target}: core/ may depend on " +
                       " and ".join(sorted(CORE_HALVES)) + " only, which hold constants")


def main():
    directories = sys.argv[1:]
    if not directories or not all(os.path.isdir(directory) for directory in directories):
        sys.exit(__doc__)
    found = list(faults(directories))
    for line in found:
        print(line, file=sys.stderr)
    if found:
        sys.exit(f"check-dependencies: {len(found)} includes break the dependency rule (tools/check_dependencies.py says what it is)")


if __name__ == "__main__":
    main()
