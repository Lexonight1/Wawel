#!/usr/bin/env python3
"""The template for a new CPU (adapters/arch/arch_template) is whole: what
tools/new_arch.py makes of it stops at its blanks, and once they are gone it is a system
that compiles and links, with registers of 64 bits and of 32.

    python3 tests/arch_template_test.py        (make test-arch-template)

Nothing builds the template itself, so it would go out of date without a word: a function
the kernel begins to ask of a machine, a header that moves, an argument that changes. This
follows the template's own instructions in a copy of the tree, for a CPU that does not
exist. Each blank is made a compiler's warning in place of an error, the few that are
values are given this host's compiler, and everything is built: the kernel, every program
and the disk. Required are:

  * as it is made, the build stops and names a blank;
  * with the blanks gone it builds, and the compiler has nothing to say but that what the
    blanks stood for is not used yet;
  * every blank was met on the way: one in a file nothing includes stops nobody;
  * every function of the template is one that a port declares, that another file calls,
    or that is the family's own.

What it cannot show is that the blanks ask for the right thing. Nothing runs.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

TREE = ("Makefile", "core", "ports", "kernel", "adapters", "tools")
FAMILY, CHIP, UART = "probe", "probechip", "probeuart"
PLACEHOLDERS = re.compile(r"newcpu|newchip|newuart|newbits", re.IGNORECASE)
# The blanks of the makefiles, which are values: this host's compiler and its flags.
VALUES = {
    "CC": "gcc", "LD": "ld", "OBJCOPY": "objcopy", "ARCH_QEMU": "false", "ARCH_MACHINE": "",
    "ARCH_CODE_CFLAGS": "-mgeneral-regs-only -mno-red-zone",
    "ARCH_SIZE_CFLAGS": {"64": "-m64", "32": "-m32 -march=i686 -mno-80387"},
    "ARCH_SIZE_LDFLAGS": {"64": "-m elf_x86_64", "32": "-m elf_i386"},
}
# Builds with code of their own in the template.
TEST_FLAGS = "-DEXO_KERNEL_FAULT_TEST -DEXO_MAILBOX_TEST"
BLANK = re.compile(r'^#error "blank.*"$', re.MULTILINE)
# What a blank leaves behind: a parameter, a variable or a static function not used yet.
UNUSED = re.compile(r"\[-W(unused-[a-z-]+|cpp)\]$")


def fail(text):
    sys.exit(f"arch template: FAIL: {text}")


def build(tree, size, flags=""):
    """Build everything for probe_<size>; (exit status, output)."""
    alone = {name: value for name, value in os.environ.items() if not name.startswith("MAKE")}
    done = subprocess.run(["make", f"ARCH={FAMILY}_{size}", f"EXTRA_CFLAGS={flags}", "all"],
                          cwd=tree, env=alone, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    return done.returncode, done.stdout


def made_files(tree):
    for part in ("common", "64", "32"):
        for directory, _, names in os.walk(f"{tree}/adapters/arch/{FAMILY}_{part}"):
            yield from (os.path.join(directory, name) for name in names)


def fill(path, size):
    """Take the blanks out of one file; the warnings that stand for them now."""
    with open(path, encoding="utf-8") as made:
        text = made.read()
    marks = []

    def mark(_):
        marks.append(f"{os.path.relpath(path).split('adapters/arch/')[1]} blank {len(marks) + 1}")
        return f'#warning "{marks[-1]}"'

    def value(blank):
        given = VALUES[blank[1]]
        return f"{blank[1]} = {given if isinstance(given, str) else given[size]}"

    text = BLANK.sub(mark, text)
    text = re.sub(r"^(\w+) *= \$\(error blank[^\n]*?\)(?= \$|$)", value, text, flags=re.MULTILINE)
    text = re.sub(r'^ASSERT\(0, "blank.*"\)\n', "", text, flags=re.MULTILINE)
    if re.search(r"blank: |#error", text):
        fail(f"{path}: a blank of a form this test does not know")
    with open(path, "w", encoding="utf-8") as made:
        made.write(text)
    return marks


def symbols(objects, kind):
    """The names nm gives of that kind (a letter) in these objects."""
    listed = subprocess.run(["nm", *objects], check=True, capture_output=True, text=True).stdout
    return set(re.findall(rf"^[0-9a-f ]* {kind} (\S+)$", listed, re.MULTILINE))


def check_filled(tree, size, marks):
    status, output = build(tree, size)
    if status:
        fail(f"{size} bits, with the blanks gone:\n{output[-3000:]}")
    for line in output.splitlines():
        if "warning: " in line and not UNUSED.search(line):
            fail(f"{size} bits: {line}")
    unmet = [mark for mark in marks if mark not in output]
    if unmet:
        fail(f"{size} bits: nothing stops at: {', '.join(unmet)}")

    # What the template defines and who asks for it. The entry stubs are blanks, so what
    # only they call is known by the family's name.
    directory = f"{tree}/build/{FAMILY}_{size}"
    objects = [f"{directory}/{name}" for name in os.listdir(directory) if name.endswith(".o")]
    own = {os.path.splitext(os.path.basename(path))[0] for path in made_files(tree)
           if path.endswith((".c", ".S"))}
    defined = symbols([f"{directory}/{name}.o" for name in own], "T")
    asked = symbols(objects, "U")
    for name in os.listdir(f"{tree}/ports/outbound"):
        with open(f"{tree}/ports/outbound/{name}", encoding="utf-8") as port:
            code = re.sub(r"/\*.*?\*/", "", port.read(), flags=re.DOTALL)
        asked |= set(re.findall(r"\b((?:arch|mmu)_\w+)\(", code))
    idle = {name for name in defined - asked if not name.startswith((FAMILY, "_start", "arch_enter_"))}
    if idle:
        fail(f"{size} bits: nothing asks for {', '.join(sorted(idle))}")

    status, output = build(tree, size, TEST_FLAGS)
    if status:
        fail(f"{size} bits, {TEST_FLAGS}:\n{output[-3000:]}")


def main():
    os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
    with tempfile.TemporaryDirectory(prefix="exo-arch-template-") as tree:
        for name in TREE:
            (shutil.copytree if os.path.isdir(name) else shutil.copy)(name, os.path.join(tree, name))
        start = [sys.executable, "tools/new_arch.py", FAMILY, "--chip", CHIP, "--uart", UART,
                 "--sizes", "64", "32"]
        subprocess.run(start, cwd=tree, check=True, stdout=subprocess.DEVNULL)
        if subprocess.run(start, cwd=tree, capture_output=True).returncode == 0:
            fail("new_arch.py made a CPU over one that exists")
        files = list(made_files(tree))
        for path in files:
            with open(path, encoding="utf-8") as made:
                if PLACEHOLDERS.search(made.read() + os.path.basename(path)):
                    fail(f"{path}: a placeholder is left")

        for size in ("64", "32"):
            status, output = build(tree, size)
            if status == 0 or "blank: " not in output:
                fail(f"{size} bits, as it is made: the build did not stop at a blank:\n{output[-2000:]}")

        common, sizes = [], {"64": [], "32": []}
        for path in files:
            size = next((s for s in sizes if f"/{FAMILY}_{s}/" in path), None)
            (sizes[size] if size else common).extend(fill(path, size or "64"))
        with ThreadPoolExecutor() as both:
            list(both.map(lambda size: check_filled(tree, size, common + sizes[size]), sizes))
    print(f"Architecture template: {len(common)} blanks for a family and {len(sizes['64'])} for a size, "
          "each met; without them a system of 64 bits and one of 32 build. PASS")


if __name__ == "__main__":
    main()
