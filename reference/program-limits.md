# Programs larger than the first ones: image, stack, floating point, files

Looked up, read and measured on 2027-01-02, before lifting four limits: a program's image
(32 KiB), its stack (one page), floating point (no register of it is saved) and a file's
size (512 bytes written, 128 KiB for the whole filesystem). "Today" and "as it is" below are
that day, before the change.

## Seen in search results only, not read in full

Pointers, not checked facts.

* **Who loads a program.** Zircon's kernel "is not directly involved in normal program
  loading": a program in user mode creates a process, maps memory into it and starts it
  (https://fuchsia.googlesource.com/zircon/+/jj_test/docs/program_loading.md).
* **Switching the floating-point registers.** Leaving one program's values in the
  registers, switched off, until another uses them can leak them on affected Intel CPUs
  (CVE-2018-3665, Stecklina and Prescher, https://arxiv.org/pdf/1806.07480); the remedy
  named is to save and load them at every switch.
* **What a small C library asks for.** picolibc: `read`, `write`, `lseek`, `open`,
  `close`, `sbrk`, `_exit`, by what a program uses
  (https://github.com/picolibc/picolibc/blob/main/doc/os.md).
* **Files that survive a power cut.** littlefs alternates between two metadata blocks and
  copies a file's block instead of overwriting it
  (https://github.com/littlefs-project/littlefs, DESIGN.md), which is ExoFS's
  arrangement too.

## This kernel, as read before the change

* The image passes through three copies: the shell's buffer, one contiguous run of
  kernel frames (`spawn_from_user()` in `ports/inbound/syscall_io.c`), the task's own
  frames (`load_segment()` in `core/elf/elf_loader.c`).
* A capability stands for each page. While a program is being started the shell holds its
  file's pages and pays for the task's, so a program costs its size twice.
* The stack needs nothing of the kernel: a task may bind a frame of its own at any free
  page of its gigabyte (`SYS_CAP_BIND`), and nothing is mapped below `0x50000000`, so the
  page below the stack is a guard already.
* The kernel's sectors end at LBA 1352 at most (393 and 960 sectors after the first 64).
  Nothing uses what follows.
* The worker reads the superblock and both table copies again whenever nothing is in
  flight (`read_superblock()` in `adapters/user/apps/fs_server.c`), though it alone writes
  its shard.
* `shell.elf` has 32 KiB on the disk and is 25,224 bytes on the PC, 29,440 on ARM.

## Measured

On the host (i9-12900K, a performance core), `core/cap/cap.c` and `core/exofs/exofs.h` as
they are, built with `-Os`; medians of 301, the same within 2% in a second run. The page
tables are left out, so the first column is a lower bound.

| Pages | Give a task its pages | End it |
|---|---|---|
| 8 | 3,200 cycles | 14,500 |
| 64 | 25,000 | 111,000 |
| 256 | 101,000 | 450,000 |

Ending costs about 1,760 cycles a page: `exo_cap_revoke()` walks the whole table for each.

| CRC32 of | as it is, bit by bit | 1 KiB of tables | 8 KiB of tables |
|---|---|---|---|
| 2,560 bytes, a table copy today | 55,300 cycles | 13,400 | 2,600 |
| 16,896 bytes | 365,000 | 88,100 | 16,800 |

`FXSAVE` and `FXRSTOR` together: 96 cycles.

Programs linked with a full C library (NetBSD's, static, x86-64), text, data and bss:
`echo` 279,440 bytes, `cat` 287,525, `ls` 495,692, a shell 956,228. Programs on a small C
library have not been measured.

A first run of the measurement gave 40 cycles a page for ending a task: the stand-in for
freeing a frame was empty and the compiler had removed the walk.
