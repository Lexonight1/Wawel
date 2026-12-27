# CPU time as something programs hold

Looked up on 2026-12-27, before planning time-slice capabilities and a directed yield for
this kernel. Page numbers are the PDF's pages in `papers/`.

## Aegis (Engler, Kaashoek, O'Toole, SOSP 1995)

**The CPU is a vector of slices, walked round robin, allocated like memory** (p. 7):

> Aegis represents the CPU as a linear vector, where each element corresponds to a time
> slice. Time slices are partitioned at the clock granularity and can be allocated in a
> manner similar to physical memory. Scheduling is done "round robin" by cycling through
> the vector of time slices. A crucial property of this representation is position, which
> encodes an ordering and an approximate upper bound on when the time slice will be run.

It goes on: a long-running program could take contiguous slices to save context
switches, an interactive one "several equidistant time slices to maximize
responsiveness".

**The program does its own context switch, and is fined for taking too long** (p. 7–8).
Timer interrupts mark a slice's beginning and end and are delivered to the application,
whose handlers save and restore its registers.

> Fairness is achieved by bounding the time an application takes to save its context:
> each subsequent timer interrupt (which demarcates a time slice) is recorded in an
> excess time counter. Applications pay for each excess time slice consumed by forfeiting
> a subsequent time slice. If the excess time counter exceeds a predetermined threshold,
> the environment is destroyed.

**A yield names its target and gives the rest of the slice** (p. 13):

> Aegis includes a yield primitive to donate the remainder of a process' current time
> slice to another (specific) process. Applications can use this simple mechanism to
> implement their own scheduling algorithms.

Their demonstration: an application-level stride scheduler that holds slices and "on
every time slice wakeup ... calculates which process is to be scheduled and yields to it
directly"; three counting processes given a 3:2:1 allocation came out "very close to
idealized" (Figure 3). The system call table (p. 7) lists `Yield`: "Yield processor to
named process".

**Control transfer between programs carries the slice with it** (p. 9):

> Asynchronous calls donate only the remainder of the current time slice to the callee.
> Synchronous calls donate the current time and all future instantiations of it; the
> callee can return the time slice via a synchronous control transfer call back to the
> original caller.

**Not in the paper:** what becomes of a slice whose owner is blocked (whether the slice
is skipped or idles), who may take a free slice (beyond "allocated in a manner similar
to physical memory"), and several CPUs. Aegis ran on uniprocessor MIPS DECstations; the
paper names a second exokernel, Glaze, "being built for an experimental SPARC-based
shared-memory multiprocessor" (p. 6), and says nothing of how it shares its CPUs.

## seL4 scheduling contexts (Lyons, McLeod, Almatary, Heiser, EuroSys 2018)

**A scheduling context is a budget in a period, on one core** (p. 4): "representing an SC
by a period, T, and a budget, C"; and

> In a multicore system, an SC represents the right to access a particular core. Core
> migration, e.g. for load balancing, is policy that should not be imposed by the kernel
> but implemented at user level. A thread is migrated by replacing its SC with one tied
> to a different core.

**Handing out time needs an authority, one capability per core** (p. 4):

> Setting budgets is admission control and requires appropriate privilege. The total
> available time on a core is represented in a (virtual) per-core scheduling-control
> capability, sched_control, which provides this privilege.

**A thread with no time of its own does not run, except on time it is lent** (p. 6): a
passive server "has no SC of its own, and is therefore not runnable, except on a
client's borrowed SC". The tutorial says the same of any thread: it "must have a
scheduling context configured with non-zero budget and period in order to be picked by
the scheduler".

**Why they dropped the older L4 donation of a time slice** (p. 6):

> Past L4 kernels avoided the scheduler by time-slice donation, where a server could
> execute on the client's time slice. While fast, this model is unprincipled and hard, if
> not impossible, to analyse. For example, the time slice may expire during the server's
> execution, after which the server will run on its own time slice. The server's
> execution time is not consistently accounted, and there is no temporal isolation.

Their replacement lends the whole context for the length of the call: "the server
executes on the client's SC, until it replies to the request". Its cost (p. 6): "If a
passive server exhausts its budget, it and any waiting clients are blocked until the
budget is replenished."

**A yield-to exists, for user-level schedulers** (p. 7): "an explicit yield which allows
threads with access to a SC cap to move that SC to the front of the scheduler queue for
its priority, enabling user-level scheduling."

**Revocation** (p. 14): "our scCaps, like all seL4 capabilities, can be revoked at any
time", against Composite, whose time capabilities "cannot be revoked unless empty".

## Seen in a search result only, not read

* Elphinstone and Heiser, *From L3 to seL4: What Have We Learnt in 20 Years of L4
  Microkernels?* (SOSP 2013): lazy scheduling and the direct process switch on IPC, and
  their reassessment. A copy is at https://www.cs.yale.edu/flint/cs428/doc/L3toseL4.pdf.

## What this means for this kernel

* Aegis and seL4 answer "one set of slices or one per CPU" differently from what was
  chosen here on 2026-12-27 (one shared set, any CPU runs the next slice's owner). seL4
  ties time to a core and leaves migration to user level; Aegis had one CPU. A shared set
  keeps this kernel's behaviour on several CPUs as it is, and it means a slice here is a
  share under contention, not an exclusive stretch of one CPU: with four CPUs and two
  runnable tasks both run all the time, whatever they hold.
* Both systems put the handing out of time behind an allocation step that a program must
  be entitled to (Aegis: as for memory; seL4: `sched_control`). Neither returns a dead
  owner's time to whoever gave it; in Aegis it would be free again, as a freed page is.
* A directed yield that gives "the remainder of the current slice" is Aegis's primitive
  and also exactly what seL4's authors call unprincipled for a server working on a
  client's behalf: the remainder can end while the server is still working. It is a tool
  for a program that schedules others on its own time, not a way to bill a server's work
  to its client. This kernel keeps no account of CPU time at all (`struct task` in
  `core/sched/sched.h` has no such field), so nothing here can be "charged" to anyone.

## What was built from this (2026-12-27)

`CLAUDE.md`, section 3, "CPU time", has the rules; `LEXICON.md` the terms. In short: 32
slices walked round robin by every CPU, each held through a capability; one capability
for the pool of free slices, passed from init to the shell; a directed yield that lends
the rest of a turn. Aegis's own experiment (three processes at 3:2:1 on a scheduler's
slices, Figure 3) is `tests/time_app.c`, run by `tests/time_slice_qemu.py`.

Taken from Aegis: the vector, round robin, slices allocated like memory, the yield to a
named task. Not taken: position as something a program chooses, and the upcalls at a
slice's start and end with their excess-time counter. Taken from seL4: an authority for
handing time out, and that a task without time runs only on time it is lent. Not taken:
budgets and periods, time tied to one core, and the lending of a whole scheduling
context for the length of a call.
