# reference — what was looked up, kept for the next time

Everything researched for this project is kept here (since 2026-12-27): the source
itself where it could be fetched, and notes that say what it was read for, with the
passages that mattered quoted and their page given.

* `papers/` holds the fetched files. It is **not in git** (`.gitignore`): the papers are
  their publishers' and authors', and this repository may be published. The table below
  says where each came from, so a missing file can be fetched again.
* One notes file per question, named after the question, in this directory. Notes are in
  git. A note separates three things: what a source says (quoted, with the page), what
  was only seen in a search result or recalled and not read, and what we concluded for
  this kernel.

## Sources

| File in `papers/` | What it is | Fetched from | On |
|---|---|---|---|
| `engler-1995-exokernel-sosp.pdf` | Engler, Kaashoek, O'Toole: *Exokernel: An Operating System Architecture for Application-Level Resource Management*, SOSP 1995 | https://pdos.csail.mit.edu/6.1810/2019/readings/engler95exokernel.pdf | 2026-12-27 |
| `lyons-2018-scheduling-context-capabilities-eurosys.pdf` | Lyons, McLeod, Almatary, Heiser: *Scheduling-Context Capabilities: A Principled, Light-Weight Operating-System Mechanism for Managing Time*, EuroSys 2018 | https://sel4.systems/Research/pdfs/scheduling-context-capabilities.pdf | 2026-12-27 |

| `qemu-9.2.0-docs-system-arm-virt.rst` | QEMU's page on the ARM `virt` machine (its options, and where a guest finds the device tree) | https://gitlab.com/qemu-project/qemu/-/raw/v9.2.0/docs/system/arm/virt.rst | 2026-12-27 |
| `linux-6.6-arm64-booting.rst` | Linux's boot protocol for 64-bit ARM (the state a kernel is entered in, the `Image` header) | https://raw.githubusercontent.com/torvalds/linux/v6.6/Documentation/arch/arm64/booting.rst | 2026-12-27 |
| `consoles/helenos_console.c` | HelenOS's console server (BSD 3-Clause): a picture and an input queue for each console, the switch caught on the key | https://raw.githubusercontent.com/HelenOS/helenos/master/uspace/srv/hid/console/console.c | 2026-12-28 |
| `consoles/minix_console.c` | MINIX 3's console driver: each console in a part of the adapter's memory, switched by the adapter's start address | https://raw.githubusercontent.com/Stichting-MINIX-Research-Foundation/minix/master/minix/drivers/tty/tty/arch/i386/console.c | 2026-12-28 |
| `consoles/linux_vt.c`, `consoles/linux_keyboard.c` | Linux's virtual terminals and the key that switches them (GPL-2.0: read, nothing copied) | https://raw.githubusercontent.com/torvalds/linux/master/drivers/tty/vt/vt.c and `.../keyboard.c` | 2026-12-28 |
| `consoles/fuchsia_virtcon_README.md` | Fuchsia's virtual console, its README (says nothing on switching) | https://fuchsia.googlesource.com/fuchsia/+/refs/heads/main/src/bringup/bin/virtcon/README.md | 2026-12-28 |
| `linux-6.6-uapi-psci.h` | The PSCI function numbers and results, as Linux has them | https://raw.githubusercontent.com/torvalds/linux/v6.6/include/uapi/linux/psci.h | 2026-12-27 |

Read on the web and not kept as a file:

| What | Where | On |
|---|---|---|
| seL4 MCS tutorial (scheduling contexts, `SchedControl`, passive servers, `YieldTo`) | https://docs.sel4.systems/Tutorials/mcs.html | 2026-12-27 |
| FreeBSD's kernel message buffer (`sys/kern/subr_msgbuf.c`, BSD-2-Clause) | https://raw.githubusercontent.com/freebsd/freebsd-src/main/sys/kern/subr_msgbuf.c | 2026-12-27 |
| Linux's printk ring buffer, the overview comment (`kernel/printk/printk_ringbuffer.c`, GPL-2.0: read, nothing copied) | https://raw.githubusercontent.com/torvalds/linux/master/kernel/printk/printk_ringbuffer.c | 2026-12-27 |

Fetched and kept in git, because their own terms allow copying:

| File | What it is | Fetched from | On |
|---|---|---|---|
| `../LICENSE` | The PolyForm Noncommercial License 1.0.0, the terms this project is published under. Byte for byte the official text (sha256 `ffcca38841adb694b6f380647e15f17c446a4d1656fed51a1e2041d064c94cc8`); the same 700 words, wrapped differently, as `PolyForm-Noncommercial-1.0.0.md` at tag `1.0.0` of github.com/polyformproject/polyform-licenses. | https://polyformproject.org/licenses/noncommercial/1.0.0.txt | 2026-12-27 |
| `licences/polyform-licence-texts-terms.md` | The terms the PolyForm licence texts themselves are under (`LICENSE.md` of that repository): they may be copied; a changed text must drop the PolyForm name. | https://raw.githubusercontent.com/polyformproject/polyform-licenses/1.0.0/LICENSE.md | 2026-12-27 |

## Notes

| File | Question |
|---|---|
| `cpu-time.md` | How have other kernels handed CPU time to programs as something they hold, and what does a directed yield donate? |
| `licence.md` | Which licence lets anyone use the system for free and makes commercial use something to pay for? |
| `trace.md` | How do other kernels keep a record of what they did (FreeBSD's KTR, Linux's ring buffer, Zircon's ktrace), and why is this one's a single ring under the kernel lock? |
| `console-log.md` | How do other kernels keep their console's text for reading back (FreeBSD's message buffer, Linux's printk ring), and why is this one's a ring of tagged characters written without a lock? |
| `aarch64-port.md` | What are the rules of QEMU's 64-bit ARM machine that a port must not guess: entry, other CPUs, interrupts, page tables, the user-access window, randomness? With the probe it was measured by, in `aarch64-probe/`. |
| `table-commit.md` | Is writing a new table over the copy that is not live a known design, and what does making it asynchronous rest on? |
