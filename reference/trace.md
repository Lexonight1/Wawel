# A flight recorder in the kernel: how others build one

Looked up on 2026-12-27, before writing `core/trace/`. The question: a record of what the
kernel did (who ran on which CPU, which syscalls, which interrupts), kept in memory and
read out by a program. Three kernels, each quoted from its own documentation; the quotes
are short and exact, and where a page does not answer a question it says so here.

## FreeBSD: KTR

`ktr(4)`, `ktr(9)` and `ktrdump(8)` (https://man.freebsd.org/cgi/man.cgi?query=ktr&sektion=4,
`...&sektion=9`, https://man.freebsd.org/cgi/man.cgi?query=ktrdump&sektion=8).

* It is compiled in by an option: the only mandatory option to enable it is `options KTR`.
* One buffer for the machine. `ktr(9)`, under BUGS: "Currently there is one global buffer
  shared among all CPUs."
* A record: "Each event is logged with a file name and source line number of the
  originating CTR call"; the dump can print "the CPU number that each entry was logged
  from" and "the thread ID for each entry", and a timestamp.
* "KTR provides a circular buffer of events"; "By default the buffer contains 1024
  entries." What happens to the oldest entry when it is full is not said in so many words.
* It is read out of the kernel's memory: `ktrdump` will "dump the contents of the kernel
  ktr trace buffer", by default from `/dev/mem`.
* How writers on different CPUs are kept apart: not said on these pages.

## Linux: the ftrace ring buffer

"Lockless Ring Buffer Design" (https://www.kernel.org/doc/html/latest/trace/ring-buffer-design.html).

* A buffer for each CPU, and no lock for the writer: "No two writers can write at the same
  time (on the same per-cpu buffer)", and "the writers will never take a lock to write to
  the ring buffer."
* Two things it can do when full: in one mode "the producer will stop writing to the
  buffer", in the other "the producer will overwrite the older data", which "will lose the
  oldest events".
* The reader is kept out of the writers' way by a page of its own: "The reader has its own
  page to use."

## Zircon (Fuchsia): ktrace

"Recording a kernel trace" (https://fuchsia.dev/fuchsia-src/development/tracing/advanced/recording-a-kernel-trace).

* Not a build option: "The size of the trace buffer is fixed at boot time", by a kernel
  argument.
* "The kernel writes records to an internal buffer", in a format of its own, and a tool
  takes them out to be viewed elsewhere.
* One buffer or several, and what happens when it is full: not said on that page.

## What this kernel does, and why

One ring for all CPUs, written under the kernel lock, in a build with `-DEXO_TRACE` only.

* **One ring, as FreeBSD has.** Linux needs a ring for each CPU because its writers take
  no lock, and pays for it with a lockless algorithm and with events from different CPUs
  that have to be put in order by their times. Here every place that records already holds
  the kernel lock: the syscall entry, the scheduler, the tick, an interrupt for a driver,
  the message paths. So one ring costs no more contention than there is, its order is the
  order things happened in on the whole machine, and reading it needs no sorting and no
  argument about memory ordering. The price is that a place which runs without the lock
  cannot record: a mailbox message between CPUs, a kernel fault. Nothing asks for those
  yet. (The design first proposed for this was a ring for each CPU.)
* **Overwrite the oldest,** as Linux's second mode does, and count what was lost: the
  record is of the last moments, which is what one wants after something has gone wrong.
* **A build option,** as FreeBSD's is: with it off, `exo_trace()` is nothing, its
  arguments are not evaluated, and the kernel and every program are the same bytes as
  before (compared on all three machines, 24 files, on 2026-12-27).
* **The reader stops the recording.** Neither page above says how its reader avoids
  recording itself; here a read-out prints through the kernel, so every line would be two
  more events. The first read stops the recording, and a read that comes back short lets
  it go on.
* **Times are the CPU's counter**, raw, with its rate in the read-out's header: the kernel
  clock's microseconds are too coarse for a syscall, and every machine has such a counter.
