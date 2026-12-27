# Committing a table without blocking

Looked up on 2026-12-27, before making the filesystem worker's table commit
asynchronous. The question was narrow: this filesystem keeps two copies of each shard's
table and writes the new one over the copy that is not live. Is that a known design, and
what does it rest on?

## Seen in search results only, not read in full

Nothing here was fetched and read as a document; these are what a web search returned
about LMDB, the database that is the best-known user of the same idea. Treat them as
pointers, not as checked facts.

* LMDB keeps two meta pages and uses the one with the higher transaction number, ignoring
  the other (Wikipedia, "Lightning Memory-Mapped Database":
  https://en.wikipedia.org/wiki/Lightning_Memory-Mapped_Database). ExoFS's two table
  copies and its generation counter are the same arrangement.
* Its author's stated reason for two pages is that writes to separate pages do not
  interfere with each other, and that running without syncs can break consistency after
  a crash (openldap-devel list, 2018:
  https://www.openldap.org/lists/openldap-devel/201806/msg00003.html). ExoFS states the
  same two assumptions in `CLAUDE.md`, section 4: a write never damages sectors outside
  its range, and a flush is honoured.
* A fork, libmdbx, keeps three meta pages, so that one committed page is never at risk
  while another is written (https://erthink.github.io/libmdbx/intro.html).

## What this kernel's own code says, which is what the change rests on

Read on 2026-12-27:

* Every disk backend flushes the drive's cache after a write, before the write is
  reported done, whether the task blocked on it or submitted it: interrupt-driven AHCI
  (`adapters/arch/x86_64/ahci_dma.c`, the `flushing` state), polled AHCI (the `0xEA`
  after a write in the same file), IDE (`0xE7` in `ata_pio.c`), virtio (a flush request
  after the data, `adapters/virtio/virtio_blk.c`).
* The asynchronous submit takes up to 8 sectors inside one page, lets a task write only
  inside the filesystem's sectors, and hands back whatever tag the task gave
  (`ports/inbound/syscall_block_async.c`). A table copy is at most 5 sectors.
* On an AHCI disk a write is not queued: it waits until the drive holds no read and
  holds back the reads behind it (`CLAUDE.md`, section 4). So a worker that no longer
  blocks during a table write does not make the drive serve reads during it; what it
  can do is take requests and have them waiting at the drive. How much that is worth is
  a measurement, not a deduction.

## What came of it (2026-12-27)

The asynchronous commit was written, tested and measured, and changed nothing the mixed
benchmark shows: the third point above was the whole story. With twelve runs a side in
turn, read p99 at queue depth 28 was 15.05 against 14.82 million cycles and every other
figure's range overlapped as well. It was not merged; it is on the branch
`async-commit` of the development repository, which is not published. `CLAUDE.md`, known issues, has the numbers and what they mean for where
to look next: at the disk, for one that queues writes.
