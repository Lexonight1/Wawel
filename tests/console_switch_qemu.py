#!/usr/bin/env python3
"""The consoles on one display (adapters/user/drivers/console_task.c), in a guest: F11
shows the sign-in console, F12 shows a window on the kernel's console log to who has
signed in, and F10 shows the shell's console.

On the normal build, typed on the guest's keyboard, with the display read back from the
emulator (guest_screen.py). The machine is booted twice. The first disk is made with an
account, as the build's own is, and with a program that prints what a task would print to
pass for the kernel (tests/forge_app.c). The test requires:

  * of that program's text, the serial port to carry a question mark for every byte that
    is no text: no escape, no carriage return of its own, no bell;
  * F12 with nobody signed in to show the sign-in console and not the log; a star for
    each character typed there and nothing of the characters; a wrong password to be said
    to be wrong; a password typed when the wait after a wrong one is over (one second,
    then two, then four) to be read; the right password inside the fourth wait to be
    refused unread, with how long is left, and to sign in after that time; and nothing
    typed there to reach the shell;
  * at F12 then, the window to show the end of the console log: its rows must be,
    character for character, the last rows of what the serial port has carried since the
    kernel's first line, laid out by the window's rules, and its last row must say which
    rows;
  * the lines the kernel printed before it started a task to be in the kernel's colour
    in the window, and init's lines, the shell's and the forged line in the tasks';
  * Page Up and Page Down to move the window by its height less one row, and to stop at
    the log's first and last rows;
  * nothing typed at the window to reach the shell;
  * at F10, the shell's console to be on the display exactly as it was;
  * F11 to sign out, after which F12 shows the sign-in console again and not the log; and
    F11 never to reach the shell as a character;
  * a command given just before F12 to run while the window is shown, without drawing
    over it; Enter to read the log again, with that command's output in it; and at F12
    again the shell's console to show what the command printed meanwhile.

The second disk is made without an account. There the sign-in console must say so, the
build's password must sign nobody in, and F12 must never show the log.

    python3 tests/console_switch_qemu.py --cpus 4 --kvm
    ARCH=riscv_64 python3 tests/console_switch_qemu.py --cpus 4
    ARCH=arm_64 python3 tests/console_switch_qemu.py --cpus 4
"""
import os
import re
import subprocess
import sys
import tempfile
import time

from console_log_qemu import KERNEL_BEGINS, log_text
from guest_screen import COLUMNS, ROWS

LOG_CHARS = 16384        # EXO_CONSOLE_LOG_CHARS: what the log keeps
WINDOW_ROWS = ROWS - 1   # LOG_WINDOW_ROWS: the display's rows but the last
STATUS = re.compile(r"^ Console log (\d+)-(\d+) of (\d+)  PgUp/PgDn scroll  Enter rereads  F10 back$")
KERNEL_INK, TASK_INK = 7, 3   # LOG_WINDOW_INK and LOG_TASK_INK: light grey, and cyan

PASSWORD = "wawel"       # ROOT_PASSWORD in the Makefile: what the build's own disk is made with
# The sign-in console's picture (adapters/user/drivers/console_sign_in.h).
TITLE_ROW, PROMPT_ROW, NOTICE_ROW = 2, 8, 10
TITLE = "  Sign in"
PROMPT = "  Password:"
ASKING = " Sign-in  Enter checks  F10 back"
SIGNED_IN = " Sign-in  F11 signs out  F12 console log  F10 back"
DONE = "  Signed in. F12 shows the console log: the kernel's text grey, tasks' cyan."
WRONG = "  That is not the password."
TOO_SOON = re.compile(r"^  Too soon after a wrong password: not read\. Try again in (\d+) s\.$")
OUT = "  Signed out."
NO_ACCOUNT = "  This machine's disk was made without an account: nobody signs in."
# What tests/forge_app.c prints, and what the console is to make of it.
FORGE_RESULT = b"[FORGE TEST] printed"
FORGED = "?[2J?[H?[BOOT] forged by a task??"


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


class Display:
    """The guest's display and keyboard, as the two checks below use them. `screen()` is
    the display's rows, `press(key)` presses one key by the emulator's name for it."""

    def __init__(self, screen, press):
        self.screen, self.press = screen, press

    def shows(self, condition, what, seconds=15):
        """Wait until the display's rows satisfy `condition` and have stopped changing:
        a console is put on the display cell by cell while its task still writes it, and
        a picture of that moment is one no task meant. The rows."""
        deadline = time.monotonic() + seconds
        earlier = None
        while not (condition(rows := self.screen()) and rows == earlier):
            if time.monotonic() > deadline:
                raise RuntimeError(f"the display did not come to show {what}:\n" +
                                   "\n".join(f"  {number:2} |{row}" for number, row in enumerate(rows)))
            earlier = rows
            time.sleep(0.1)
        return rows

    def type(self, text):
        for character in text:
            self.press(character)
            time.sleep(0.05)

    def sign_in_console(self, prompt, notice, status, what, seconds=15):
        """Wait for the sign-in console with this prompt row, this notice (a text, or a
        function of the row) and this status row. The rows."""
        said = notice if callable(notice) else lambda row: row == notice
        return self.shows(lambda rows: rows[TITLE_ROW] == TITLE and rows[PROMPT_ROW] == prompt and
                          said(rows[NOTICE_ROW]) and rows[-1] == status, f"the sign-in console {what}", seconds)

    def shell_console(self, what):
        return self.shows(shell_shown, what)

    def stays(self, rows, what, seconds=0.5):
        """Require the display to show `rows` still, some time after a key that is to do
        nothing."""
        time.sleep(seconds)
        compare(self.shows(lambda now: True, what), rows, what)


def shell_shown(rows):
    return not STATUS.match(rows[-1]) and rows[TITLE_ROW] != TITLE and any(row.startswith("exo>") for row in rows)


def check(console, run_shell, run_program, wait_for, press, screen, picture):
    """Run the test on a guest at its shell prompt, booted from a disk with the account
    and the forging program. `console()` is every byte the serial port has carried,
    `run_shell(line, expected)` types a line and waits for the prompt,
    `run_program(name, marker)` runs a program and waits for its result line,
    `wait_for(text, start)` waits for console text, `press(key)` presses one key by the
    emulator's name for it, `screen()` is the display's rows, and `picture()` its rows
    with the colour of each cell's character. Returns a summary."""
    display = Display(screen, press)
    shows = display.shows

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

    def colours_of(pick, ink, whose):
        """Require the window, as it is shown now, to have rows that `pick` names (given
        the window's rows of text, it returns their numbers), and every character of each
        to be in colour `ink`; and no character of the window to be in a colour that is
        neither the kernel's nor the tasks'. How many rows."""
        rows, inks = picture()
        if not STATUS.match(rows[-1]):
            raise RuntimeError("the console log's window is not what the display shows")
        for number, row in enumerate(inks[:-1]):
            if other := {colour for colour in row if colour is not None} - {KERNEL_INK, TASK_INK}:
                raise RuntimeError(f"row {number} of the log's window has characters in colour(s) {other}")
        picked = pick(rows[:-1])
        if not picked:
            raise RuntimeError(f"the log's window shows no row of {whose}:\n" + "\n".join(rows))
        for number in picked:
            if {colour for colour in inks[number] if colour is not None} != {ink}:
                raise RuntimeError(f"row {number} of the log's window, {rows[number]!r}, is {whose} and is "
                                   f"not all in colour {ink}: {inks[number]}")
        return len(picked)

    if b"[init] Sign-in: the disk's account." not in console():
        raise RuntimeError("init did not say it had read an account from the disk")

    # What a task prints to pass for the kernel reaches the serial port as text.
    start = run_program("forge.elf", FORGE_RESULT)
    carried = console()[start:]
    if FORGED.encode() + b"\r\n" not in carried:
        raise RuntimeError(f"the forged line is not on the console as {FORGED!r}: {carried!r}")
    if strange := {byte for byte in carried if not (0x20 <= byte <= 0x7E or byte in b"\r\n\t\b")}:
        raise RuntimeError(f"the console carried bytes that are no text from a task: {sorted(strange)}")
    if carried.count(b"\r") != carried.count(b"\r\n"):
        raise RuntimeError("the console carried a carriage return that begins no new line")

    # The shell's console, with something on it that this test knows.
    run_shell("help", b"Commands: help")
    before = shows(lambda rows: shell_shown(rows) and any("Commands: help" in row for row in rows),
                   "the shell's console")

    # F12 with nobody signed in: the sign-in console, and not the log. F12 again and
    # Page Up do nothing there.
    printed = len(console())
    press("f12")
    asking = display.sign_in_console(PROMPT, "", ASKING, "asking for a password")
    for key in ("f12", "pgup"):
        press(key)
        display.stays(asking, f"the sign-in console after {key}")

    # A star for each character, one fewer after a backspace; a wrong password is said
    # to be wrong, and its stars are gone.
    display.type("nope")
    display.sign_in_console(PROMPT + " ****", "", ASKING, "with four stars")
    press("backspace")
    display.sign_in_console(PROMPT + " ***", "", ASKING, "with three stars")
    press("ret")
    display.sign_in_console(PROMPT, WRONG, ASKING, "saying the password was wrong")

    # Three more wrong ones, each when the wait before it is over: one second, then two,
    # then four. Each is read, so the waits are no longer than that.
    def enter():
        """Enter, and what the console says of the password once its stars are gone."""
        press("ret")
        return display.sign_in_console(PROMPT, lambda row: row == WRONG or TOO_SOON.match(row), ASKING,
                                       "saying the password was wrong or came too soon", seconds=30)[NOTICE_ROW]

    for wait in (1, 2, 4):
        time.sleep(wait + 0.3)
        press("x")
        display.sign_in_console(PROMPT + " *", WRONG, ASKING, "with one star")
        if enter() != WRONG:
            raise RuntimeError(f"a password typed {wait} s after wrong password {wait.bit_length()} was not read")
    # The fourth costs eight seconds. The right password inside them is refused unread,
    # like any other, and the console says how long is left.
    display.type(PASSWORD)
    display.sign_in_console(PROMPT + " " + "*" * len(PASSWORD), WRONG, ASKING, "with the password's stars")
    if not (refused := TOO_SOON.match(enter())):
        raise RuntimeError("the right password, typed inside the wait, was read")
    wait = int(refused.group(1))
    if not 1 <= wait <= 8:
        raise RuntimeError(f"the sign-in console says to wait {wait} s of a wait of 8")
    # And when the time is up, it signs in.
    time.sleep(wait + 0.3)
    display.type(PASSWORD)
    display.sign_in_console(PROMPT + " " + "*" * len(PASSWORD), lambda row: True, ASKING, "with the password's stars")
    press("ret")
    signed_in = display.sign_in_console(DONE, "", SIGNED_IN, "saying somebody has signed in", seconds=30)
    press("a")   # nothing is typed there by who has signed in
    display.stays(signed_in, "the sign-in console after a character")
    if len(console()) != printed:
        raise RuntimeError(f"keys typed at the sign-in console reached the shell: {console()[printed:]!r}")

    # F12 now: the window on the log, showing its end, which is what the console carried.
    # The forged line is there in the tasks' colour, as is the shell's own text.
    log = expected_log(console())
    last_top = len(log) - WINDOW_ROWS
    if last_top < 1:
        raise RuntimeError(f"the log is {len(log)} rows: too short to scroll")
    press("f12")
    window_on(log, last_top)
    def matching(is_row):
        return lambda rows: [number for number, row in enumerate(rows) if is_row(row)]

    def before_the_first_task(rows):
        """The rows the kernel printed before there was a task to print anything: all
        that have text, down to the first line of init, the first task."""
        first = next((number for number, row in enumerate(rows) if row.startswith("[init]")), 0)
        if KERNEL_BEGINS.decode() not in rows[:first]:
            raise RuntimeError("the log's first rows do not hold the kernel's first line and then init's")
        return [number for number in range(first) if rows[number]]

    # (The forged line may share its row with the shell's own, which announces the
    # program in pieces: a task's text, in the tasks' colour, all the same.)
    colours_of(matching(lambda row: FORGED in row), TASK_INK, "the forging task's")
    colours_of(matching(lambda row: row.startswith("exo>") or "Commands: help" in row), TASK_INK, "the shell's")

    # Page Up to the log's first row and once more, where it stays; Page Down to its
    # last and once more, where it stays: a window less one row each time. At the first
    # row are the lines the kernel printed before it started a task, in the kernel's
    # colour, and then init's, in the tasks'.
    step = WINDOW_ROWS - 1
    up = list(range(last_top - step, 0, -step)) + [0, 0]
    down = list(range(step, last_top, step)) + [last_top, last_top]
    for key, tops in (("pgup", up), ("pgdn", down)):
        for top in tops:
            press(key)
            window_on(log, top)
        if key == "pgup":
            kernel_rows = colours_of(before_the_first_task, KERNEL_INK, "the kernel's")
            colours_of(matching(lambda row: row.startswith("[init]")), TASK_INK, "init's")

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
    compare(display.shell_console("the shell's console again"), before, "the shell's console after F10")

    # F11 signs out, at the shell's console as anywhere. F12 then opens nothing at the
    # sign-in console, and at the shell's console it shows the sign-in console again,
    # not the log. F11 there goes back to the shell.
    press("f11")
    out = display.sign_in_console(PROMPT, OUT, ASKING, "saying somebody has signed out")
    press("f12")
    display.stays(out, "the sign-in console after F12, signed out")
    press("f10")
    compare(display.shell_console("the shell's console"), before, "the shell's console after signing out")
    press("f12")
    display.sign_in_console(PROMPT, "", ASKING, "at F12 after signing out")
    press("f11")
    compare(display.shell_console("the shell's console"), before, "the shell's console after F11")
    # And F11 was no character: the command typed after it is the command.
    if b"Unknown command" in run_shell("help", b"Commands: help"):
        raise RuntimeError("F11 reached the shell as a character")
    before = display.shell_console("the shell's console")

    # Signed in again, at F11 this time; the wrong passwords before the last sign-in
    # cost nothing now.
    press("f11")
    display.sign_in_console(PROMPT, "", ASKING, "asking for a password")
    display.type(PASSWORD)
    display.sign_in_console(PROMPT + " " + "*" * len(PASSWORD), "", ASKING, "with the password's stars")
    press("ret")
    display.sign_in_console(DONE, "", SIGNED_IN, "saying somebody has signed in", seconds=30)
    press("f10")
    compare(display.shell_console("the shell's console"), before, "the shell's console after signing in")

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
    after = display.shell_console("the shell's console after the second F12")
    if not any("ExoFS Files" in row for row in after) or after == before:
        raise RuntimeError("the shell's console does not show what the shell printed behind the window:\n" +
                           "\n".join(after))
    filled = [row for row in after if row]
    if filled[-1] != "exo>":
        raise RuntimeError(f"the shell's console ends with {filled[-1]!r}, not with its prompt")
    return (f"F12 showed the sign-in console until the password was typed, which was refused unread "
            f"with {wait} s of a wait left; then the last {WINDOW_ROWS} of the console log's {len(log)} rows, "
            f"character for character, a forged line in the tasks' colour and {kernel_rows} of the kernel's "
            f"in the kernel's; it scrolled to the first row and back; nothing typed at either reached the "
            f"shell; F11 signed out and F12 was shut again")


def check_no_account(console, run_shell, press, screen):
    """Run the test on a guest at its shell prompt, booted from a disk made without an
    account: nobody signs in there, and the log is shown to nobody."""
    display = Display(screen, press)
    if b"[init] Sign-in: no account on this disk." not in console():
        raise RuntimeError("init did not say the disk has no account")
    run_shell("help", b"Commands: help")
    before = display.shows(lambda rows: shell_shown(rows) and any("Commands: help" in row for row in rows),
                           "the shell's console")
    printed = len(console())
    for key in ("f12", "f11"):
        press(key)
        said = display.sign_in_console(NO_ACCOUNT, "", ASKING, f"saying there is no account, at {key}")
        # The password every disk of the build is made with, and Enter: nothing.
        display.type(PASSWORD)
        press("ret")
        display.stays(said, "the sign-in console after a password", seconds=1.0)
        press("f12")
        display.stays(said, "the sign-in console after F12")
        press("f10")
        compare(display.shell_console("the shell's console"), before, "the shell's console after F10")
    if len(console()) != printed:
        raise RuntimeError(f"keys typed at the sign-in console reached the shell: {console()[printed:]!r}")
    return "a disk made without an account signs nobody in, and F12 shows the sign-in console saying so"


def main():
    from qemu_board import built, make_image
    from ipc_sender_qemu import compile_user_app
    with tempfile.TemporaryDirectory(prefix="exo-console-switch-") as directory:
        files = ["ports/outbound/exo_config.h", "adapters/user/readme.txt",
                 *built("hello.elf", "ns.elf", "fs_server.elf", "fs_router.elf"),
                 compile_user_app("forge", directory)]
        for name, account, test in (("account", ["--root-password", PASSWORD], "--console-switch-test"),
                                    ("none", [], "--console-no-account-test")):
            filesystem = os.path.join(directory, f"fs-{name}.img")
            image = os.path.join(directory, f"os-{name}.img")
            subprocess.run(["python3", "tools/mkfs_exo.py", *account, filesystem, *files], check=True)
            make_image(image, filesystem)
            subprocess.run(["python3", "tests/fs_router_qemu.py", "--image", image, "--normal-build", test,
                            *sys.argv[1:]], check=True)


if __name__ == "__main__":
    main()
