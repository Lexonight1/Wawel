#!/usr/bin/env python3
"""Run a host test against copies of the code it tests with one thing broken each.

    python3 tests/broken_versions.py tests/broken_versions/sched_slices.py [word ...]

A test that passes proves little until it has been seen to fail: for each broken version
the test must fail, and one it passes on is a hole in the test. The input is a list (a
Python file under tests/broken_versions/) that names a make target and the broken
versions:

    TARGET = "test-sched-slices"
    BROKEN = [
        ("core/sched/sched.c", "a sleeping task is taken", "<text as it is>", "<text broken>"),
    ]

The output is one line for each, and a count:

    caught            the test failed on it, or did not end
    MISSED            the test passed: it does not check this
    DOES NOT BUILD    the broken text does not compile, so nothing was tried
    NOT FOUND         the text as it is occurs no longer, or more than once: the list is
                      out of date with the code

A list whose target is not a test program but a check the build makes of itself names
the command that is the check, by how it begins (TEST = "python3 tools/check_dependencies.py");
"caught" then means the check refused the copy.

Words after the list run only the broken versions whose description contains one of them.
The exit status is 0 only if every one that was run was caught.

Nothing in the working tree is touched. The tree is copied (what git tracks, and what is
new and not ignored), each version is broken in the copy, and the copy runs the target as
`make <target> SANITIZE=1` prints it, so a list needs to know nothing of compiler flags.
The test is run on the unbroken copy first: if it fails there, nothing after it would
mean anything.
"""
import argparse
import os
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


def run_target(commands, directory, test="build/"):
    """Run the target's commands in order. Returns "passed", "failed" (a test program,
    a command that begins with `test`, exited non-zero or did not end) or "unbuilt"
    (anything else failed), with the first line the failing command printed."""
    for command in commands:
        is_test = command.startswith(test)
        try:
            done = subprocess.run(command, shell=True, cwd=directory, capture_output=True,
                                  text=True, timeout=TIMEOUT_SECONDS)
        except subprocess.TimeoutExpired:
            return ("failed" if is_test else "unbuilt"), f"(did not end in {TIMEOUT_SECONDS} s)"
        if done.returncode:
            said = (done.stderr.strip() or done.stdout.strip()).splitlines()
            return ("failed" if is_test else "unbuilt"), (said[0][:120] if said else "")
    return "passed", ""


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("list", help="a list under tests/broken_versions/")
    parser.add_argument("words", nargs="*", help="run only the versions whose description has one of these")
    args = parser.parse_args()
    os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
    listed = runpy.run_path(args.list)
    target, broken = listed["TARGET"], listed["BROKEN"]
    # A list whose target is a check of the build's, not a test program, says how the
    # check's command begins: TEST = "python3 tools/check_dependencies.py".
    test = listed.get("TEST", "build/")

    counts = {"caught": 0, "MISSED": 0, "DOES NOT BUILD": 0, "NOT FOUND": 0}
    with tempfile.TemporaryDirectory(prefix="exo-broken-") as copy:
        copy_tree(copy)
        commands = commands_of(target, copy)
        result, said = run_target(commands, copy, test)
        if result != "passed":
            sys.exit(f"{target} does not pass on the code as it is ({result}): {said}")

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
                result, said = run_target(commands, copy, test)
                with open(os.path.join(copy, path), "w", encoding="utf-8") as source:
                    source.write(text)
                verdict = {"failed": "caught", "passed": "MISSED", "unbuilt": "DOES NOT BUILD"}[result]
            counts[verdict] += 1
            print(f"{verdict}: {description}" + (f"   [{said}]" if verdict not in ("caught", "MISSED") else ""),
                  flush=True)

    others = ", ".join(f"{count} {verdict}" for verdict, count in counts.items() if verdict != "caught" and count)
    print(f"{target}: {counts['caught']} caught" + (f", {others}" if others else ", none missed"))
    sys.exit(0 if not others else 1)


if __name__ == "__main__":
    main()
