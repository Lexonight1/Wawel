#!/usr/bin/env python3
"""Run a host test against copies of the code it tests with one thing broken each.

    python3 tests/broken_versions.py tests/broken_versions/sched_slices.py [word ...]
    python3 tests/broken_versions.py tests/broken_versions      (every list: about 13 minutes)

A test that passes proves little until it has been seen to fail: for each broken version
the test must fail, and one it passes on is a hole in the test. The input is a list (a
Python file under tests/broken_versions/) that names a make target and the broken
versions:

    TARGET = "test-sched-slices"
    BROKEN = [
        ("core/sched/sched.c", "a sleeping task is taken", "<text as it is>", "<text broken>"),
    ]

The output is one line for each, and a count:

    caught            the test failed on it, or did not end; what it said is in brackets
    MISSED            the test passed: it does not check this
    DOES NOT BUILD    the broken text does not compile, so nothing was tried
    NOT FOUND         the text as it is occurs no longer, or more than once: the list is
                      out of date with the code

A list whose target is not a test program but a check the build makes of itself names
the command that is the check, by how it begins (TEST = "python3 tools/check_dependencies.py");
"caught" then means the check refused the copy.

A test can fail on a broken version for a reason that has nothing to do with what was
broken, and it counts as caught all the same; so each caught line ends with what the
failing command said, and the last line says how each was caught: by an assertion of the
test's, by a sanitizer, by a check of a fuzz target's, by an error a script raised, by
not ending, or otherwise. The last two kinds, and any reason that does not read like the
thing that was broken, are for a person to look at. A test that says its failure in
words of its own names them in its list (SAYS = r"<a regular expression>"): the first
line it matches is then what is shown.

Words after the list run only the broken versions whose description contains one of them.
The exit status is 0 only if every one that was run was caught.

A list is true of the code on the day it is written and goes out of date without a
word: code moves under it (its text is then NOT FOUND), or a later change takes the
teeth out of the test's case (a version is then MISSED that was caught before). Given
the directory in place of a list, every list in it is run, one line for each, so that
all of them can be looked at again after a group of changes.

Nothing in the working tree is touched. The tree is copied (what git tracks, and what is
new and not ignored), each version is broken in the copy, and the copy runs the target as
`make <target> SANITIZE=1` prints it, so a list needs to know nothing of compiler flags.
The test is run on the unbroken copy first: if it fails there, nothing after it would
mean anything.
"""
import argparse
import os
import re
import runpy
import shutil
import subprocess
import sys
import tempfile

TIMEOUT_SECONDS = 120  # for one command; a test that does not end has not passed


def copy_tree(destination):
    """The working tree as it is now, without what git ignores."""
    listed = subprocess.run(["git", "ls-files", "--cached", "--others", "--exclude-standard"],
                            check=True, capture_output=True, text=True).stdout.splitlines()
    for path in listed:
        if not os.path.isfile(path):
            continue  # deleted in the working tree
        target = os.path.join(destination, path)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        shutil.copy(path, target)


def commands_of(target, directory):
    """What `make <target> SANITIZE=1` would run in the copy, one command a line."""
    printed = subprocess.run(["make", "-n", target, "SANITIZE=1"], cwd=directory, check=True,
                             capture_output=True, text=True).stdout
    return [line for line in printed.splitlines() if line.strip()]


# How a failing test says why, most telling first: (what the line holds, the kind of reason).
REASONS = (("Assertion", "an assertion"), ("INVARIANT:", "a fuzz target's check"),
           ("ERROR: AddressSanitizer", "a sanitizer"), ("ERROR: LeakSanitizer", "a sanitizer"),
           ("ERROR: ThreadSanitizer", "a sanitizer"), ("WARNING: ThreadSanitizer", "a sanitizer"),
           ("runtime error:", "a sanitizer"), ("AssertionError", "an assertion"))
NOT_ENDING = "not ending"


def why(output, returncode, says=None):
    """What a failing command said of its failure, and what kind of reason that is. The
    most telling line it printed: one the list says is the test's own way of saying it;
    an assertion's or a sanitizer's; the last line of a script's traceback; a line that
    says FAIL; otherwise its last line."""
    lines = [line.strip() for line in output.splitlines() if line.strip()]
    for line in lines:
        if says and re.search(says, line):
            return line, "what the test printed"
    for marker, kind in REASONS:
        for line in lines:
            if marker in line:
                return line, kind
    if any(line.startswith("Traceback") for line in lines):
        return lines[-1], "an error a script raised"
    for line in lines:
        if "FAIL" in line or "ERROR" in line or "error:" in line:
            return line, "what the test printed"
    if returncode < 0:
        return f"ended by signal {-returncode}" + (f": {lines[-1]}" if lines else ""), "a signal"
    return (lines[-1] if lines else f"exit status {returncode}, and not a word"), "its exit status"


def run_target(commands, directory, test="build/", says=None):
    """Run the target's commands in order. Returns "passed", "failed" (a test program,
    a command that begins with `test`, exited non-zero or did not end) or "unbuilt"
    (anything else failed), with what the failing command said and the kind of reason."""
    for command in commands:
        is_test = command.startswith(test)
        try:
            done = subprocess.run(command, shell=True, cwd=directory, capture_output=True,
                                  text=True, errors="replace", timeout=TIMEOUT_SECONDS)
        except subprocess.TimeoutExpired:
            return ("failed" if is_test else "unbuilt"), f"did not end in {TIMEOUT_SECONDS} s", NOT_ENDING
        if done.returncode:
            said, kind = why(done.stdout + "\n" + done.stderr, done.returncode, says)
            return ("failed" if is_test else "unbuilt"), said[:200], kind
    return "passed", "", ""


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("list", help="a list under tests/broken_versions/")
    parser.add_argument("words", nargs="*", help="run only the versions whose description has one of these")
    args = parser.parse_args()
    os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
    if os.path.isdir(args.list):
        failed = 0
        for name in sorted(os.listdir(args.list)):
            if not name.endswith(".py"):
                continue
            done = subprocess.run([sys.executable, __file__, os.path.join(args.list, name)], capture_output=True,
                                  text=True, errors="replace")
            last = (done.stdout.strip().splitlines() or [done.stderr.strip()[-200:]])[-1]
            print(f"{'ok  ' if done.returncode == 0 else 'LOOK'} {name[:-3]}: {last}", flush=True)
            failed += done.returncode != 0
            if done.returncode:
                for line in done.stdout.splitlines():
                    if not line.startswith("caught"):
                        print(f"       {line}")
        sys.exit(1 if failed else 0)
    listed = runpy.run_path(args.list)
    target, broken = listed["TARGET"], listed["BROKEN"]
    # A list whose target is a check of the build's, not a test program, says how the
    # check's command begins: TEST = "python3 tools/check_dependencies.py".
    test = listed.get("TEST", "build/")
    says = listed.get("SAYS")

    counts = {"caught": 0, "MISSED": 0, "DOES NOT BUILD": 0, "NOT FOUND": 0}
    with tempfile.TemporaryDirectory(prefix="exo-broken-") as copy:
        copy_tree(copy)
        commands = commands_of(target, copy)
        result, said, _ = run_target(commands, copy, test, says)
        if result != "passed":
            sys.exit(f"{target} does not pass on the code as it is ({result}): {said}")
        kinds = {}

        for path, description, old, new in broken:
            if args.words and not any(word in description for word in args.words):
                continue
            with open(os.path.join(copy, path), encoding="utf-8") as source:
                text = source.read()
            if text.count(old) != 1:
                verdict, said = "NOT FOUND", f"{text.count(old)} matches in {path}"
            else:
                with open(os.path.join(copy, path), "w", encoding="utf-8") as source:
                    source.write(text.replace(old, new))
                result, said, kind = run_target(commands, copy, test, says)
                with open(os.path.join(copy, path), "w", encoding="utf-8") as source:
                    source.write(text)
                verdict = {"failed": "caught", "passed": "MISSED", "unbuilt": "DOES NOT BUILD"}[result]
                if verdict == "caught":
                    kinds[kind] = kinds.get(kind, 0) + 1
            counts[verdict] += 1
            print(f"{verdict}: {description}" + (f"   [{said}]" if verdict != "MISSED" else ""), flush=True)

    others = ", ".join(f"{count} {verdict}" for verdict, count in counts.items() if verdict != "caught" and count)
    how = ", ".join(f"{count} by {kind}" for kind, count in sorted(kinds.items(), key=lambda item: -item[1]))
    print(f"{target}: {counts['caught']} caught" + (f" ({how})" if how else "") +
          (f", {others}" if others else ", none missed"))
    sys.exit(0 if not others else 1)


if __name__ == "__main__":
    main()
