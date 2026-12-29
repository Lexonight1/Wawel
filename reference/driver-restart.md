# A disk's driver as a task, and what happens when it dies

Looked up on 2026-12-29, before the virtio disk's driver is moved out of the kernel on
the two machines that have one. Three questions: who holds a request while its driver is
gone, how a client finds the driver again, and how a service is named without a table
anyone can fill. The sources are in `papers/driver-restart/`; `README.md` says where each
was fetched from.

## What the sources say

### MINIX 3: the file server keeps the request, and block I/O can be done again

Herder, Bos, Gras, Homburg, Tanenbaum, *Failure Resilience for Device Drivers* (DSN
2007), section 6.2, "Recovering Block Drivers":

> If a disk driver [...] crashes, transparent recovery without loss of data is possible,
> since disk block I/O is idempotent. If I/O was in progress at the time of the failure,
> the IPC rendezvous will be aborted by the kernel, and the file server marks the request
> as pending. Then, the file server blocks and waits until the disk driver has been
> restarted and pending I/O requests can be retried.

> Once the driver has been restarted, the reincarnation server publishes the new IPC
> endpoint in the data store and the file server is notified. At this point, the file
> server updates its device-driver mappings [...]. Finally, the file server checks
> whether there are any pending I/O requests, and if so, it reissues the failed disk
> operations.

Who restarts, in the same section: "the reincarnation server directly restarts failed
disk drivers from a copy in RAM", since a recovery script could not be read from a disk
whose driver is down. What it does not promise, also there:

> our design is meant to provide recovery in the event of driver crashes, but is not
> designed to detect silent data corruption

How the client finds the new driver, section 5.3: a restarted component has a new
endpoint, and

> This information is disseminated through the data store, a simple name server that
> stores stable component names along with the component's current IPC endpoint. The
> reincarnation server is responsible for keeping this naming information up to date.

The name is kept current by the one task that restarts, not by whoever claims it.

### seL4's driver framework: the driver never sees the data

Heiser and others, *sDDF Design* (release 0.7, 2026), section 4.2, on the memory a
driver, its clients and the device share:

> Note that while the driver holds references into the data region, it only passes these
> between the virtualiser and the device; the driver never needs to access the actual
> data transferred. The data region is therefore not mapped into the driver's address
> space, reducing the trust required in the driver.

and, section 4.2.2, on who turns a client's reference into an address the device is told:

> references to the data region on the client side of the virtualiser are represented as
> offsets relative to the start of the region, while the driver side uses I/O-space
> addresses. Translating between those references is one of the duties of the
> virtualisers.

Its threat model (chapter 2) has an attacker in full control of any driver that is not
in the trusted base, and trusts the framework and the virtualiser. The part that names
memory to the device is trusted; the part that runs the device's protocol need not be.

### Genode: no table of names; the parent routes

*Genode Foundations* 25.05, "The init component", "Session routing":

> If a child announces a service, it is up to the parent to decide if and how to make
> this service accessible to its other children. When a child requests a service, the
> parent may deny the session request, delegate the request to its own parent, implement
> the requested service locally, or open a session at one of its other children.

There is no name a stranger can claim: who serves what to whom is the parent's
configuration. The same page has the monitoring a restart needs ("Each component
registers a heartbeat signal handler [...] at its parent").

### The virtio specification and QEMU: a write without the flush feature is stable

VIRTIO 1.3, section 5.2.6.2 (in `papers/dma/virtio_v1.3_csd01.html`):

> A write becomes stable once it is completed and one or more of the following
> conditions is true: 1. neither VIRTIO_BLK_F_CONFIG_WCE nor VIRTIO_BLK_F_FLUSH feature
> were negotiated, but VIRTIO_BLK_F_FLUSH was offered by the device; [...] 3. a
> VIRTIO_BLK_T_FLUSH request is sent after the write is completed and is completed
> itself.

QEMU 11.1.0 does that (`hw/block/virtio-blk.c`, `virtio_blk_set_status()`): when the
driver sets DRIVER_OK without the configurable-cache feature, the drive's write cache is
switched on only if the driver took the flush feature (`blk_set_enable_write_cache(s->blk,
virtio_vdev_has_feature(vdev, VIRTIO_BLK_F_WCE))`). A driver that takes neither has a
disk that writes through.

## Seen in search results only, not read

* Fuchsia's and Redox's driver restart. Not followed up.
* The sDDF's block-device classes in its code; only the design document was read.

## What holds in this kernel (read 2026-12-29)

* **The disk is behind a port.** `struct block_ops` (`ports/outbound/block.h`): one
  request at a time, polled (`sync_io`), and a queue of requests with a completion
  call-back each (`submit_irq`). The syscalls a task makes (`ports/inbound/syscall_io.c`,
  `syscall_block_async.c`) know nothing of the device: they check the capability and
  the sectors, pin the task's frames, and hand the block layer physical segments.
* **The kernel reads the disk before any task exists** (`kernel/main.c`): it chooses the
  boot disk by reading each candidate's identity, polled, and refuses to go on unless
  exactly one matches (`core/block/block.c`); then it switches that disk to interrupts.
* **The virtio disk's driver is 442 lines in the kernel** (`adapters/virtio/virtio_blk.c`):
  the handshake, one polled request, and the interrupt-driven half: a queue of 272
  waiting requests, 32 with the device at once, a write alone and flushed, a request not
  returned in 3,000 ticks failing the disk for good.
* **A task that drives a virtio device does it through a queue the kernel keeps**
  (`adapters/virtio/virtio_task_queue.c`): the kernel resets the device, does the
  handshake (taking "VIRTIO 1" and no other feature), owns the queue's frame, pins and
  writes every address. A request names memory the *driver* holds; a disk request's
  memory is its client's.
* **A task learns that another is gone** through a doorbell the other could ring
  (`exo_notification_task_exit()` in `syscall_notify.c`), and the first task keeps its
  right to the machine's devices, so it can hand a device to a second driver.
* **Nothing restarts a server today,** and the name server (`adapters/user/apps/ns.c`)
  keeps 16 names with no look at whether their tasks still run.

## What follows for a design

MINIX 3 keeps a request with the driver's client and has the client do it again; that
works because a block request can be done twice. Here the kernel already holds every
request, pinned, behind a port, so the same recovery needs nothing of the clients: the
block layer can hand a request to a second driver as it handed it to the first.

The sDDF's split is the one the kernel-held queue already made for the keyboard and the
display: what names memory to the device is trusted, what runs the device's protocol is
not. For a disk it goes one step further than for a display, because the kernel also
knows what a disk request *is* (which sectors, which way, whose memory): it can write
the whole request itself and leave the driver only the decisions (which request next,
how many at once, how long to wait).

Without the flush feature there is one kind of write and no flush to order after it.

## What was decided (2026-12-29)

The disk's driver stays in the kernel. Counted function by function, the design in
which the kernel writes each request left a task about 50 of the driver's 352 lines to
take over, made the kernel larger by the driver's commands and their checks, and cost
every request a wake-up and two kernel calls; the design in which the driver is a server
gives one task every user's sectors and takes the choice of the boot disk out of the
kernel. The name server took what this note found for it: a name follows its task, and
the names of the system's services are kept for those entitled to them, as MINIX 3's
data store keeps its names current through the one task that restarts.
