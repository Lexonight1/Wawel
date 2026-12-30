# Signing in at the console, and telling the kernel's text from a program's

Looked up on 2026-12-29, before the sign-in console (F11) is built and the window on the
console log (F12) is closed to anyone who has not signed in. Three questions: how a user
knows the prompt that asks for a password is the system's, how a password's verifier is
kept, and how the log shows who wrote a line. The sources are in `papers/sign-in/`;
`README.md` says where each was fetched from.

## What the sources say

### A key no program can take: Linux's secure attention key

`Documentation/security/sak.rst` (Linux 6.6):

> An operating system's Secure Attention Key is a security tool which is provided as
> protection against trojan password capturing programs. It is an undefeatable way of
> killing all programs which could be masquerading as login applications. Users need to
> be taught to enter this key sequence before they log in to the system.

The protection is a key that reaches the system and never a program, pressed before the
password is typed.

### A verifier that is expensive to guess: NIST SP 800-63B, section 5.1.1.2

> Verifiers SHALL store memorized secrets in a form that is resistant to offline attacks.
> Memorized secrets SHALL be salted and hashed using a suitable one-way key derivation
> function. [...] Examples of suitable key derivation functions include Password-based
> Key Derivation Function 2 (PBKDF2) [...]. A memory-hard function SHOULD be used because
> it increases the cost of an attack.

> the iteration count SHOULD be as large as verification server performance will allow,
> typically at least 10,000 iterations.

and on guessing at the prompt:

> Verifiers SHALL implement a rate-limiting mechanism that effectively limits the number
> of failed authentication attempts that can be made on the subscriber's account

PBKDF2 itself is RFC 8018, section 5.2; RFC 7914, section 11, has test vectors for it
with HMAC-SHA-256 ("passwd" and "salt", one iteration; "Password" and "NaCl", 80,000).

## Not read

* What HelenOS and MINIX 3 do at sign-in. Not looked up.
* A memory-hard function (scrypt, Argon2), which NIST prefers: each needs a good deal
  more code and memory than PBKDF2, in a task that has one page of stack. Not weighed
  further than that.

## What holds in this kernel (read 2026-12-29)

* **A console key never reaches the shell or a program.** The console task takes F10,
  F11 and F12 out of the input ring itself (`console_key_action()` in
  `adapters/user/drivers/console_switch.h`), and a serial terminal cannot send one. F11
  does nothing yet.
* **A program draws nothing on the display.** The display shows cells the shell writes
  (`adapters/user/shell/vga.c`) or the console task's own picture; a program's
  `SYS_PRINT` goes to the serial port and into the console log (`print_user()` in
  `ports/inbound/syscall_io.c`, then `put()` in `kernel/console.c`). The shell can be
  made to show a program's words, by `cat` for one.
* **A task's bytes reach the serial port as they are,** control characters included, and
  nothing in the log says who wrote a character. The shell itself sends a backspace
  there when a character is deleted.
* **The kernel's own text is plain ASCII:** no source file under `kernel/`, `core/`,
  `ports/` or `adapters/` holds a byte above 0x7F. A slot of the console log is 16 bits,
  eight for the character and eight for the lap it was written in, stored at once
  (`core/console/console_log.c`).
* **Reading the log is root's, with the right to inspect tasks**; the console task has
  both, and opens its window at F12 for whoever is at the keyboard.
* **Nothing in Ring 3 computes a hash.** The kernel has SipHash-2-4 for its entropy
  (`kernel/stack_chk.c`), a keyed function with a 64-bit result, made to be fast.
* **The first task reads the disk by sector** (the shell's image, from sector 73), and the
  filesystem's superblock is at sector 137 on every machine, one sector under one
  checksum, written once by `tools/mkfs_exo.py`, with 16 bytes of volume ID at offset 72
  and nothing the system reads after them.

## What follows for a design

F11 is already what the secure attention key is: it reaches the console task and
nothing else. A sign-in console that only the console task draws, shown at F11, is a
prompt no program can imitate on the display, provided the user presses F11 first.

A verifier has to be slow to compute and salted, which rules out the hash the kernel
has; PBKDF2 with HMAC-SHA-256 is the smallest function the standard names.

The log can say who wrote each character without growing: the kernel's text never uses
the top bit of a byte, so a task's can carry it, if the kernel first reduces a task's
text to ASCII, which also takes away the control characters.

## What was built (2026-12-29)

The section before last is the kernel as it was read before the work; this is what
stands now.

* **F11 shows the sign-in console, and signs out whoever has signed in**
  (`console_key_action()` in `adapters/user/drivers/console_switch.h`). The console is a
  picture only the console task draws (`console_sign_in.h`). The machine boots to the
  shell as before; nobody has to sign in to use it.
* **One account, in the superblock.** 52 bytes at offset 88 of the `EXOFS003`
  superblock, under its checksum: 16 of salt, a count of iterations, 32 of verifier
  (`core/exofs/exofs.h`, `adapters/user/sdk/exo_account.h`). `tools/mkfs_exo.py
  --root-password` writes it. Init reads sector 137 while the disk is still its own and
  hands the console task the account in a frame, which that task copies and lets go. A
  disk without the field, or of an older format, or with a superblock that fails its
  checksum, has no account, and nobody signs in on it.
* **PBKDF2-HMAC-SHA-256** (`adapters/user/sdk/exo_pbkdf2.h`), no fewer than 10,000
  iterations and no more than a million, the verifier compared in time that does not
  depend on where two differ. The deepest stack of the console task with it is about
  2 KiB of its page (`-fstack-usage`, the three machines).
* **The wait after a wrong password is kept by the clock, not by waiting.** One second,
  doubling to 64. A password that comes before the time is up is refused unread and not
  counted, so nothing sleeps or spins for it, and the console task stays what it was: a
  task that sleeps until a key comes.
* **A task's console text is printable ASCII, new line, tab and backspace; every other
  byte is printed as a question mark** (`task_char()` in `kernel/console.c`). What a task
  printed is kept in the console log with the top bit of each character set, which the
  kernel's own text never has, and the log's window draws the two in two colours.
* **What signing in opens** is the log's window at F12. It does not change the shell's
  user, and the serial port carries the console's text whether or not anybody has signed
  in.

Not done: more than one account; a way to change the password on a running system (the
account is written when the image is made); a read-out of the log at the shell's prompt
for who has signed in; anything on the serial console, which has no key that a program
cannot send.
