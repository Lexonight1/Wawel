#!/usr/bin/env python3
"""The consoles on one display (adapters/user/drivers/console_task.c), in a guest: F12
shows a window on the kernel's console log, F12 again or F10 shows the shell's console.

On the normal build, typed on the guest's keyboard, with the display read back from the
emulator (guest_screen.py). The test requires:

  * at F12, the window to show the end of the console log: its rows must be, character
    for character, the last rows of what the serial port has carried since the kernel's
    first line, laid out by the window's rules, and its last row must say which rows;
  * Page Up and Page Down to move the window by its height less one row, and to stop at
    the log's first and last rows;
  * nothing typed at the window to reach the shell;
  * at F10, the shell's console to be on the display exactly as it was;
  * F11 to do nothing, and not to reach the shell as a character;
  * a command given just before F12 to run while the window is shown, without drawing
    over it; Enter to read the log again, with that command's output in it; and at F12
    again the shell's console to show what the command printed meanwhile.

    python3 tests/console_switch_qemu.py --cpus 4 --kvm
    ARCH=riscv64 python3 tests/console_switch_qemu.py --cpus 4
    ARCH=aarch64 python3 tests/console_switch_qemu.py --cpus 4
"""
import re
import subprocess
import sys
import time

from console_log_qemu import KERNEL_BEGINS, log_text
from guest_screen import COLUMNS, ROWS

LOG_CHARS = 16384        # EXO_CONSOLE_LOG_CHARS: what the log keeps
WINDOW_ROWS = ROWS - 1   # LOG_WINDOW_ROWS: the display's rows but the last
STATUS = re.compile(r"^ Console log (\d+)-(\d+) of (\d+)  PgUp/PgDn scroll  Enter rereads  F10 back$")


def log_rows(text):
    """The rows the log's window lays `text` out in: log_window_layout()'s rules
    (adapters/user/drivers/console_switch.h) for a line feed, a backspace, a full row and
    a byte that is no printable character."""
    rows = {}
    row = column = 0
    for byte in text:
        if byte == 0x0A:
            row, column = row + 1, 0
            continue
        if byte == 0x08:
            column = max(column - 1, 0)
            continue
        if column == COLUMNS:
            row, column = row + 1, 0
        rows.setdefault(row, [" "] * COLUMNS)[column] = chr(byte) if 0x20 <= byte <= 0x7E else "?"
        column += 1
    return ["".join(rows.get(number, "")).rstrip() for number in range(max(rows, default=-1) + 1)]


def expected_log(console):
    """The rows of the log, given every byte the serial port has carried: the kernel's
    text from the line feed before its first line, and of that what the log still keeps."""
    text = log_text(console)
    start = text.find(KERNEL_BEGINS)
    if start < 1:
        raise RuntimeError("the kernel's first line is not on the console")
    return log_rows(text[start - 1:][-LOG_CHARS:])


def compare(shown, expected, what):
    if shown != expected:
        both = "\n".join(f"  {number:2} |{left:<{COLUMNS}}| {right}"
                         for number, (left, right) in enumerate(zip(shown, expected)))
        raise RuntimeError(f"{what}: the display (left) is not what was expected (right):\n{both}")


def check(console, run_shell, wait_for, press, screen):
    """Run the test on a guest at its shell prompt. `console()` is every byte the serial
    port has carried, `run_shell(line, expected)` types a line and waits for the prompt,
    `wait_for(text, start)` waits for console text, `press(key)` presses one key by the
    emulator's name for it, and `screen()` is the display's rows. Returns a summary."""

    def shows(condition, what, seconds=15):
        """Wait until the display's rows satisfy `condition` and have stopped changing:
        a console is put on the display cell by cell while its task still writes it, and
        a picture of that moment is one no task meant. The rows."""
        deadline = time.monotonic() + seconds
        earlier = None
        while not (condition(rows := screen()) and rows == earlier):
            if time.monotonic() > deadline:
                raise RuntimeError(f"the display did not come to show {what}:\n" +
                                   "\n".join(f"  {number:2} |{row}" for number, row in enumerate(rows)))
            earlier = rows
            time.sleep(0.1)
        return rows

    def window(first, last, total):
        """Wait for the log's window on rows `first` to `last` (counted from 1) of `total`."""
        def is_it(rows):
            status = STATUS.match(rows[-1])
            return status and tuple(map(int, status.groups())) == (first, last, total)
        return shows(is_it, f"the console log's rows {first} to {last} of {total}")

    def window_on(rows_of_log, top):
        """Require the window to show the log's rows from `top` on, and say so."""
        visible = rows_of_log[top:top + WINDOW_ROWS]
        shown = window(top + 1, top + len(visible), len(rows_of_log))
        compare(shown[:-1], visible + [""] * (WINDOW_ROWS - len(visible)),
                f"the console log from row {top + 1}")

    def shell_shown(rows):
        return not STATUS.match(rows[-1]) and any(row.startswith("exo>") for row in rows)

    # The shell's console, with something on it that this test knows.
    run_shell("help", b"Commands: help")
    before = shows(lambda rows: shell_shown(rows) and any("Commands: help" in row for row in rows),
                   "the shell's console")

    # F12: the window on the log, showing its end, which is what the console carried.
    log = expected_log(console())
    last_top = len(log) - WINDOW_ROWS
    if last_top < 1:
        raise RuntimeError(f"the log is {len(log)} rows: too short to scroll")
    press("f12")
    window_on(log, last_top)

    # Page Up to the log's first row and once more, where it stays; Page Down to its
    # last and once more, where it stays: a window less one row each time.
    step = WINDOW_ROWS - 1
    up = list(range(last_top - step, 0, -step)) + [0, 0]
    down = list(range(step, last_top, step)) + [last_top, last_top]
    for key, tops in (("pgup", up), ("pgdn", down)):
        for top in tops:
            press(key)
            window_on(log, top)

    # Typed at the window, a command is not the shell's: nothing runs, nothing is
    # printed. ("r" and Enter read the log again, which shows its end.)
    printed = len(console())
    for key in ("l", "s", "ret"):
        press(key)
        time.sleep(0.05)
    window_on(log, last_top)
    time.sleep(1.0)
    if len(console()) != printed:
        raise RuntimeError(f"keys typed at the log's window reached the shell: {console()[printed:]!r}")

    # F10: the shell's console, as it was.
    press("f10")
    compare(shows(shell_shown, "the shell's console again"), before, "the shell's console after F10")

    # F11 does nothing, and is no character: the command typed after it is the command.
    press("f11")
    time.sleep(0.3)
    compare(shows(shell_shown, "the shell's console"), before, "the shell's console after F11")
    if b"Unknown command" in run_shell("help", b"Commands: help"):
        raise RuntimeError("F11 reached the shell as a character")

    # A command, and F12 before it has printed: it runs behind the window, which stays
    # as it is. Enter reads the log again, now with the command's output; F12 shows the
    # shell's console with what the command printed.
    printed = len(console())
    for key in ("l", "s", "ret", "f12"):
        press(key)
        time.sleep(0.03)
    shows(lambda rows: STATUS.match(rows[-1]), "the console log")
    wait_for(b"exo> ", printed)
    time.sleep(0.5)
    shows(lambda rows: STATUS.match(rows[-1]), "the console log, with the shell writing behind it")
    if b"ExoFS Files" not in console()[printed:]:
        raise RuntimeError("the command given before F12 did not run")
    log = expected_log(console())
    press("ret")
    window_on(log, len(log) - WINDOW_ROWS)
    press("f12")
    after = shows(shell_shown, "the shell's console after the second F12")
    if not any("ExoFS Files" in row for row in after) or after == before:
        raise RuntimeError("the shell's console does not show what the shell printed behind the window:\n" +
                           "\n".join(after))
    filled = [row for row in after if row]
    if filled[-1] != "exo>":
        raise RuntimeError(f"the shell's console ends with {filled[-1]!r}, not with its prompt")
    return (f"F12 showed the last {WINDOW_ROWS} of the console log's {len(log)} rows, character for "
            f"character; it scrolled to the first row and back; nothing typed there reached the shell; "
            f"F10 and F12 brought the shell's console back, with what it had printed meanwhile")


def main():
    subprocess.run(["python3", "tests/fs_router_qemu.py", "--normal-build", "--console-switch-test",
                    *sys.argv[1:]], check=True)


if __name__ == "__main__":
    main()
