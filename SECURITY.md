# Security

## Reporting a vulnerability

Please do not open a public issue for a security hole. Report it privately:

<https://github.com/Lexonight1/wawel/security/advisories/new>

(The same form is under the repository's **Security** tab, "Report a vulnerability".)
Only the maintainer sees the report.

Say what you found, on which machine (`x86_64`, `riscv64` or `aarch64`), and how to
reproduce it: a test program, the commands, and what the console printed. A report that
can be reproduced under QEMU is the most useful kind.

## What counts

Wawel is a capability kernel, so the interesting failures are those where a task gets
something it holds no capability for:

- a task reads or writes memory, a disk sector or a device it was not given;
- a task reads another user's files, or another task's output, without the right to;
- a task makes the kernel fault, hang, or run the task's own code in kernel mode;
- a capability is forged, copied where it must not be, or outlives its revocation;
- somebody who has not typed the account's password is shown the console log on the
  display, or a program is given a key or a password typed at the sign-in console, or
  draws that console, or prints text that the log's window shows as the kernel's;
- anything typed, sent over a serial port, or put on a disk image that does one of the
  above.

## What to expect

This is a research system that runs under QEMU and is not in production use. It has one
maintainer and no release schedule; there is no bounty. A report will be read and
answered, and a confirmed hole fixed in the repository with a test that fails without
the fix.

Some limits are known, and are not vulnerabilities to report: the disk's drivers run in
the kernel, not as tasks; what a server holds for its clients is not counted against
them, so one client can hold all of the filesystem router's request slots, and any user
can create files until the filesystem's 15 are taken; three tasks together can hold the three open slots of another
task's mailbox for as long as it does not take them out; and a test build with
`-DEXO_TRACE` shows every task's syscalls to whoever may inspect tasks. Signing in at the
console guards the display's window on the console log and nothing else: the serial port
carries the same text to whoever reads it, there is one account and it does not make the
shell root, the build's default password (`wawel`) is public, and whoever has the disk
image has the salted verifier (PBKDF2-HMAC-SHA-256, 10,000 iterations unless the image
was made with more) to guess against at their own speed; a short password does not
survive that. What one task can
take of the capability table, of memory and of the task table is bounded by what its
spawner gave it (`tests/exhaust_qemu.py`).
