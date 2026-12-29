# Keeping the console's text in the kernel: how others do it

Looked up on 2026-12-27, while writing `core/console/console_log.c`. The question: the
kernel's console text is gone once it has left the serial port; to show it again later it
must be kept in memory, and the console is written from every CPU and from places that
hold no lock. Two kernels, each quoted from its own source; the quotes are short and
exact. A third, Zircon's debug log, could not be fetched (the address answered 404) and
is not described here.

## FreeBSD: the message buffer

`sys/kern/subr_msgbuf.c` (https://raw.githubusercontent.com/freebsd/freebsd-src/main/sys/kern/subr_msgbuf.c,
BSD-2-Clause).

* Positions are sequence numbers, not indexes: "Read/write sequence numbers are modulo a
  multiple of the buffer size." (`#define SEQMOD(size) ((size) * 16)`), and an index is
  made from one when the buffer is touched.
* A character is stored under a spin lock. `msgbuf_addchar` takes
  `mtx_lock_spin(&mbp->msg_lock);`, and the function that stores says of itself: "The
  caller should hold the message buffer spinlock." It writes `mbp->msg_ptr[pos] = c;` and
  then moves the write sequence number on by one.
* A reader that has fallen behind is moved up to the oldest text still there, and is not
  told how much it missed: in `msgbuf_peekbytes`, when the distance is more than the
  buffer's size, `*seqp = MSGBUF_SEQSUB(mbp, wseq, mbp->msg_size);`. The same is done to
  the buffer's own read position in `msgbuf_getchar` and `msgbuf_getbytes`.
* The contents carry a checksum, a plain sum of the bytes kept up to date with every
  character, because the buffer is meant to survive a reboot: "Compute the checksum for
  the complete message buffer contents."

## Linux: the printk ring buffer

`kernel/printk/printk_ringbuffer.c`, the comment "printk_ringbuffer overview"
(https://raw.githubusercontent.com/torvalds/linux/master/kernel/printk/printk_ringbuffer.c,
GPL-2.0; read for its design, nothing of it is copied).

* Records, not characters, in two rings: "The printk_ringbuffer is made up of 2 internal
  ringbuffers:", a ring of descriptors and a ring of text blocks.
* No lock: a descriptor's state is "the key element to allow readers and writers to
  locklessly synchronize access to the data."
* A writer takes its place first and fills it afterwards, and the place says which of the
  two has happened. "Descriptors have four states:", among them reserved, "A writer is
  modifying the record.", and finalized, "The record and all its data are complete and
  available for reading."
* A reader checks what it finds against what it expected: a descriptor queried by its ID
  can be a "miss", "The descriptor being queried has an unexpected ID."; and the sample
  reader finds what it lost from the sequence numbers, `if (info.seq != seq)` followed by
  `pr_warn("lost %llu records\n", info.seq - seq);`.
* The identity a reader checks is finite, and the authors say so: "on 32-bit systems the
  number of tagged bits is relatively small such that an ABA incident is (at least
  theoretically) possible."

## What this kernel does, and why

It keeps characters, as FreeBSD does, because the console here is a stream of characters
from many tasks and the kernel, with no record boundaries to keep. Positions are counted
from the first character of the boot and never wrap, and a reader that is behind is moved
up to the oldest character kept, as in FreeBSD; the reader's position comes back from
every read, so it can work out how much it missed, which FreeBSD's reader cannot.

It takes no lock, unlike FreeBSD, because a kernel fault is reported by a CPU that may be
holding the kernel lock, with interrupts off, and a lock of the log's own would be one
more thing for that report to hang on. Without a lock the two steps of a write (take a
position, fill it) are apart, as Linux's reserve and commit are, and a reader needs to
tell a filled slot from one that is not yet. Linux keeps a state for each record. Here
each character's slot carries a tag for the lap of the ring it was written in, written in
the same store as the character: a slot whose tag is not its position's is not that
position's character, and the reader stops there.

The tag is one byte, so it repeats after 256 laps, 4 MiB of text: the same kind of bound
Linux names for its IDs on 32-bit machines. To be fooled by it a writer must be held
between its two steps, with interrupts off, while the other CPUs write those 4 MiB. A
tag as wide as the position would have no such bound and would make the ring 128 KiB for
16 KiB of text; with one byte it is 32 KiB.

Nothing here survives a reboot, so there is no checksum.
