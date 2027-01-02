# Fuzzing the syscall layer

Looked up on 2026-12-29, before a third fuzz target was written: until then only two
parsers had one (the ELF loader and the filesystem's mount code), and the syscall layer,
which is what a task talks to, had tests that were written by hand. Two questions: how
do others give a fuzzer something as stateful as a kernel's calls, and what does it take
for a mutation-based fuzzer to get past the first check. The sources are in
`papers/syscall-fuzzing/`; `README.md` says where each was fetched from.

## What the sources say

### syzkaller: a program is a sequence of calls, and results are passed on

syzkaller's internals (`docs/internals.md`):

> Each transient subprocess executes a single input (a sequence of syscalls).

and it is "a coverage-guided fuzzer". What makes a sequence more than noise is that a
later call can be given what an earlier one returned (`docs/syscall_descriptions.md`,
"Resources for syscall ordering"):

> If a syscall accepts a resource of a particular type (e.g. has `fd_cdrom` as an input),
> then it will be generally placed after a syscall that has this resource as output, so
> that the resource value can be passed between syscalls.

A capability's ID here is such a resource: 16 bits of slot and 47 of generation, which
no mutation arrives at by chance.

### libFuzzer: mutation alone stops at the first check

*Structure-Aware Fuzzing with libFuzzer* (google/fuzzing):

> the lack of an input grammar can also result in inefficient fuzzing for complicated
> input types, where any traditional mutation (e.g. bit flipping) leads to an invalid
> input rejected by the target API in the early stage of parsing.

The same page's answer is a custom mutator, or an input format the target itself reads
as structure. The second is what the two existing targets here already do in a small
way (the filesystem target makes an input's checksums right before mounting it).

## Not read

* syzkaller's coverage and its corpus minimisation, beyond that they exist.
* Fuzzers that run a kernel as a library on the host (the Linux Kernel Library with a
  fuzzer, and others). Known of, not looked up.

## What holds in this kernel (read 2026-12-29; the ELF loader has left the kernel since)

* **The whole syscall layer compiles for the host as one unit**: the capability table,
  the scheduler, the ELF loader, the console log, the block layer's shared code, the
  kernel's console and every file of `ports/inbound/`, sixteen files, with no name used
  twice. Linked alone they leave 37 symbols for the machine to supply: memory, page
  tables, the CPUs, the clock, the devices' list.
* **The kernel reaches a task's memory through the task's own address**
  (`exo_copy_from_user()` in `ports/inbound/syscall_internal.h`), after
  `exo_validate_user_buffer()` has asked the page tables. On the host an address is the
  process's own, so a task's memory has to be mapped where the kernel will look for it.
* **A PC's user addresses run up to 2^47** (`ARCH_USER_VADDR_MAX`), while the shared
  address map every program uses lies in `[0x40000000, 0x80000000)`. A host process has
  its own things in the rest.
* **The kernel's state is a short list of variables** (found with `nm` on the objects):
  the capability table and its accounts, the tasks and the round of time slices, the
  mailboxes, the interrupt books, the console log, the asynchronous block requests. The
  boot code sets some of them (`exo_cap_init()`, `sched_init()`); the rest are as the
  image has them.
* **The scheduler's list of time slices is a note**, made again when it is next read;
  the capability table is the truth (`slices_refresh()` in `core/sched/sched.c`). And a
  task ended from another CPU is that CPU's until the CPU has been told.

## What was built

`tests/fuzz/syscall_fuzz.c`, run by `make fuzz-syscall`:

* **An input is a sequence of steps, read as structure**: a syscall on one of two CPUs,
  by whichever task the scheduler has put there, or an event (the timer, an interrupt
  line, a fault in the task, bytes written into the task's own memory, a small program
  placed there to spawn). It is syzkaller's shape in one process.
* **An argument is drawn from what a task could know or should not get away with**: what
  an earlier call returned (a capability, a task), the same with one bit changed, an
  address it has mapped or one just outside, to the byte, any 64 bits, a length. That is
  the "resource" of syzkaller's descriptions without the descriptions: every call may be
  given any earlier result.
* **Seeds are short lives and short attacks**, since a fuzzer stops at the first check:
  the first task takes the machine out of its mailbox, maps memory, starts a second task
  and gives it room and time, and both do what must be refused (copy what cannot be
  copied, send twice, ask to be root again, have the kernel fill a buffer that ends
  exactly at a page's end).
* **Memory is mapped where the kernel looks for it.** Physical memory is a file in
  memory; a task's pages are that file's pages mapped again at the task's addresses,
  with the task's rights, for the address space the acting CPU has loaded. So a kernel
  access through an address the task has not mapped, or a write where it may only read,
  is a fault in the fuzzer, which no sanitizer would have seen.
* **The machine has a disk**: sectors in the fuzzer's memory, asked in turn or, once on
  interrupts, through a queue it holds until an event has the oldest request answered, in
  order or with an error. It refuses a write outside the filesystem itself.
* **What is checked after every step**: every capability counted for a task and every
  bit of room add up; a time slice is held once; what cannot be copied exists as often
  as the kernel made it; a mailbox holds one unasked message from a sender and keeps a
  slot free; a task that is not root does not become root; a CPU runs what the
  scheduler says; no capability is a missing task's or names a free frame; no frame is
  freed while mapped. **And after every input**, with every task ended: no task, no
  capability of a task's, no frame, no address space and no account is left.

What it cannot find, by how it is made: anything that needs a device's queue (there is
none); the choice of the boot disk; a fault in the real page tables (a list stands in for them);
a race between CPUs (the two take turns); anything a task maps above `0x78000000`
(refused here, because the process has its own things there); and a leak of one task's
data to another, for which nothing is checked.
