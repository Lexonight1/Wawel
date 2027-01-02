# How much may one task use up, and who decides?

Looked up on 2026-12-29, after a read of the kernel for what a hostile program can do
found nothing it can reach without a capability and three things it can use up: the
capability table, physical memory and the task table. The question was how systems
built on capabilities bound what one program consumes, and what they do about a
receiver whose queue a stranger fills.

The sources are in `papers/quotas/` (and the exokernel paper in `papers/`); the table in
`README.md` says where each was fetched from.

## What the sources say

### seL4: there is nothing to exhaust, because the kernel allocates nothing

The seL4 reference manual, section 2.4, "Kernel Memory Allocation":

> The seL4 microkernel does not dynamically allocate memory for kernel objects. Instead,
> objects must be explicitly created from application-controlled memory regions via
> Untyped Memory capabilities. Applications must have explicit authority to memory
> (through these Untyped Memory capabilities) in order to create new objects, and all
> objects consume a fixed amount of memory once created. [...] There are no arbitrary
> resource limits in the kernel apart from those dictated by the hardware, and so many
> denial-of-service attacks via resource exhaustion are avoided.

A capability is stored in a slot of a CNode, and a CNode is itself an object made from
untyped memory, so the room a task has for capabilities is memory it was given. What a
task was given is taken back as a whole (section 2.4.1, "Reusing Memory"):

> To reuse a region of memory, user code can call seL4_CNode_Revoke() on the original
> untyped capability for that region, thereby removing all children of that capability.

On a receiver's queue the same manual, section 2.3, "Kernel Objects":

> IPC is synchronous: A thread trying to send or receive on an endpoint blocks until the
> message can be delivered.

There is no queue of messages in the kernel to fill. A sender that will not wait uses
`seL4_NBSend()`, whose message is "silently dropped" if no receiver is waiting
(section 2.2, "System Calls").

### EROS and KeyKOS: a bank for each customer, and the bank can be closed

Shapiro, Smith, Farber, *EROS: a fast capability system* (SOSP 1999), section 5.1:

> Storage allocation is performed by the space bank, which owns all system storage. The
> space bank application implements a hierarchy of logical banks, each of which obtains
> its storage from its parent. [...] Every node and page used by an application is
> allocated from some particular space bank.

Of its four functions the first is "It allocates nodes and pages, optionally imposing an
allocation limit", and:

> When a space bank is destroyed, objects allocated by that bank and all sub-banks are
> either deallocated or returned to the control of its parent bank. Space banks therefore
> provide a form of explicit storage reclamation.

The bank is a program outside the kernel. The kernel's part is that every object is
made from a bank's storage and that destroying the storage makes every capability to
it invalid.

### Genode: an account for each component, and clients pay their servers

*Genode Foundations* 25.05, "Resource trading". Each component has a session with the
root component that is its account:

> Each PD session corresponds to a bank account. Initially, when opening a new account,
> there is no balance. However, by having the authority over an existing bank account
> with a balance, one can transfer funds from the existing account to the new account.

A parent gives each child a part of its own balance. What a server needs for a client
comes from the client:

> In the presence of a misbehaving client that issues an infinite amount of requests to
> the server where each request triggers a server-side allocation [...], the kernel will
> observe the server as a resource hog. [...] Genode solves this problem by letting
> clients pay for server-side allocations.

> When a child requests a session at the parent interface, it can attach a fraction of
> its quota to the new session by specifying an amount of memory to be donated to the
> server as a session argument. [...] It is returned to the client when the session is
> closed.

Capabilities were added to the same scheme in release 17.05 ("Assignment and trading of
capability quota"), and the reason given there is this kernel's situation exactly:

> On base-hw, the maximum number of capabilities is fixed at kernel-build time and used
> to dimension statically allocated data structures. [...] For this reason, capabilities
> should be regarded as a limited physical resource from the component's point of view,
> very similar to how physical memory is modeled as a limited physical resource.

> As previous versions of Genode did not impose a limit on how many capabilities a
> component could allocate, a misbehaving component could have exhausted the
> system-global capability space and thereby posed a denial-of-service threat.

> Capability quota must now be explicitly assigned to subsystems by specifying a
> caps=<amount> attribute to init's start nodes. Analogously to RAM quota, cap quota can
> be traded between clients and servers as part of the session protocol.

### The exokernel paper: what is given can be taken back by force

Engler, Kaashoek, O'Toole (SOSP 1995), in the part of section 3 on the abort protocol,
on a program that does not give a resource back when asked:

> if a library operating system fails to comply with the revocation protocol, an
> exokernel simply breaks all existing secure bindings to the resource and informs the
> library operating system.

and, on what must not be taken:

> The simplest way to deal with this is to guarantee each library operating system a
> small number of resources that will not be repossessed (e.g., five to ten physical
> memory pages).

The paper says how a resource is taken back and leaves how much each program gets to
policy outside the kernel; it gives no accounting scheme.

### Zircon: a full queue is the sender's fault

Fuchsia's `docs/concepts/kernel/ipc_limits.md`. Zircon queues messages in the kernel, as
this kernel's mailbox does:

> It requires that kernel buffers data on behalf of the senders until receivers can
> drain it. If the total rate of sending data is greater than the rate of reading the
> data over an extended period of time system can run out of kernel buffers to service
> even critical tasks.

> when the limit is crossed, a policy exception is raised in the calling thread

The limits are for each channel, so one sender's flood fills its own channel to the
receiver and no other sender's. The page also says why an error code was not chosen:

> for asynchronous systems that (in very rare occasions) return error codes such as "try
> again", the application handling code is rarely correct

## Seen in search results only, not read

* That Zircon's job policies bound how many handles or objects a job may hold: the
  search found job policies and found no such bound. Not followed up.
* KeyKOS's own description of the space bank; the EROS paper was read in its place.

## What held in this kernel before (read 2026-12-29)

* **Capabilities** are 1,024 slots of one table (`EXO_MAX_CAPS`, `core/cap/cap.h`), and
  `exo_cap_mint()` takes the next free one for whoever asks (`core/cap/cap.c`). A task
  mints frames, reply capabilities and endpoints with `SYS_CAP_MINT`
  (`ports/inbound/syscall_ipc.c`), 32 doorbells and 32 notifications
  (`ports/inbound/syscall_notify.c`), and copies with `SYS_CAP_DUP`. Nothing counts what
  a task holds.
* **Frames** come from one allocator (`core/mm/pmm.c`): a frame for each `CAP_FRAME` a
  task mints, a task's stack and image, and its page tables. Nothing counts them either.
* **Tasks** are 16 slots (`MAX_TASKS`, `core/sched/sched.h`), and spawning a program asks
  for no capability: any task may fill the table. A spawned task holds a slot whether or
  not it is ever given time.
* **A capability's owner is changed by the giver alone**: `SYS_CAP_GRANT`, and
  `SYS_CAP_DUP` for another task, make a capability the receiver's without a message and
  without its consent. What a task was given this way outlives the giver.
* **A mailbox holds four** (`MAILBOX_SLOTS`), whoever sent them. A full mailbox refuses
  the next sender, and `SYS_CAP_REPLY` then tells a replier to try again.
* **What a task holds is taken back when it ends** (`exo_cap_revoke_by_owner()`), with
  the frames behind it. What it gave away is not.
* CPU time is the one resource already handed out the exokernel's way: 32 slices, held
  by capability, given by the holder of the pool (`reference/cpu-time.md`).

## What follows for a design

Three of the four systems make the same choice, and it is the one this kernel already
made for CPU time: **what a task may consume is something it was given by whoever
started it, out of that one's own share, and the kernel only keeps the count.** They
differ in what the unit is (memory itself in seL4, a balance in Genode, a bank in EROS).
A fixed limit for every task, the same for all, is what none of them does: a server
that holds resources for many clients needs more than a program, and Genode's answer
to that is that the clients bring it.

For the mailbox there are two models. With no queue (seL4) there is nothing to fill.
With a queue (Zircon) the bound is for each sender's own channel and going over it is
the sender's fault. A mailbox of four shared by all senders is neither.

## What was built (2026-12-29)

* **Two counts, and frames need none.** The kernel counts, for each task, the
  capabilities it is counted for and the tasks it may still spawn. Every frame a task
  can take is behind a capability or a task (its page tables are bounded by its gigabyte
  of addresses), so memory is bounded by those two.
* **An allowance from the spawner, out of its own**, as Genode's `caps=` and as this
  kernel's time slices: the first task has everything, a task is spawned with room for
  exactly what the kernel made for it, and its spawner gives it more
  (`SYS_ALLOWANCE`). How much is policy outside the kernel (`exo_config.h`).
* **Clients pay**, by one rule and no field: a reply capability is on the count of the
  task it answers to, wherever it is held. A pin for a disk or device request is on the
  count of the task that asked.
* **Nobody's count is filled from outside.** A capability becomes another task's only
  from its spawner, by a message, or by a reply. Without this a quota is itself a way
  to attack: fill the victim's.
* **What a task was given goes back when it ends, and its children end with it**, as
  an EROS bank that is destroyed. A task that ends while a device still holds its
  frames leaves the pins to the nearest spawner still there.
* **A mailbox** stays a queue of four, as Zircon keeps queues, with the bound on each
  sender: one slot at a time, and one of the four kept for a reply, which only a holder
  of the task's own reply capability can send.

Not built: what a server holds for a client is the server's to bound (the router's
requests, the name server's names, the filesystem's files), and three tasks together
can still hold the three open slots of a mailbox whose owner does not empty it.
