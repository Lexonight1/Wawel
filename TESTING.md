# Testing

Host unit tests are `make test-*` targets compiled for Linux. Guest tests are
`tests/*_qemu.py` scripts that boot the image in QEMU and wait for serial-log markers;
they use temporary or snapshot disks unless noted. Test builds pass `EXO_*` flags through
`EXTRA_CFLAGS`; rebuild without them afterward (`make build/os.img`).

**Everything at once:** `tests/regression.sh` runs every host test target, the C host tests again under the sanitizers, each fuzz target for a minute, the QEMU suites on the normal build and on each test-flag build, the RISC-V suite and the PC's suites again on the RISC-V machine, and three boot loops (300 AHCI boots under KVM, 100 IDE under KVM, 60 AHCI under TCG): about 20 minutes (151 steps in 19 min 38 s on 2026-12-23), one `PASS` or `FAIL` line per step, a non-zero exit status if any step failed, each step's output in `build/regression/<step>.log`. It needs KVM and exclusive use of `build/`, and leaves the normal build in place. Run it once at the end of a group of changes; during the group run only the tests a change affects. `tests/boot_loop_qemu.py <count> [options]` is one boot loop on its own, and `tests/shell_exit_qemu.py` checks that typing `exit` ends the keyboard driver too.

## Host unit tests

- `make test-cap-id` checks capability-ID rotation, full-table behaviour and generation wrap (about 2 seconds).
- Run `make test-dma-pin` for DMA frame-reference lifetime, multi-page pinning and rollback checks.
- `make test-block` checks block-device dispatch, bounds and unsupported asynchronous requests.
- `make test-fs-server-async` runs the filesystem worker (`fs_server.c`) on the host against an in-memory ExoFS image, with a fake async submit whose completions the test delivers by hand. It checks which reads and writes may overlap, that a file is never read while written, that a size is committed only after a successful data and metadata write, that a read beginning inside a sector gets its bytes at the start of its buffer, that a short write leaves nothing of the router's page on the disk behind it, that each table goes over the copy that is not live (also twice from one snapshot, and again to the same place after a table's write failed), that a router which has gone is not answered, and that a completion for a slot with nothing in flight or of the wrong length stops the worker. It was run against 16 broken versions of the worker (`tests/broken_versions/fs_server_async.py`): the first run missed three (the read at an offset, the tail of a short write, the stray completion), which were holes in the test since it was written; all are caught. `make test-fs-power-loss` has its own list of 6 (`fs_power_loss.py`), all caught at the first run.
- `make test-pci-cap test-block-cq test-ahci-probe test-ahci-dma test-mmu` checks PCI MSI programming, completion-ring accounting, AHCI command/error handling and shared kernel mappings.
- `make test-acpi` runs the PC's ACPI table reader (`adapters/arch/x86_64/acpi.c`) on tables built in a buffer that stands for physical memory, every one at an odd address, as firmware may put them. It checks that the MADT is found through the RSDT in any place in its list; through the XSDT when the root pointer is of revision 2, and not when it is not; through the RSDT again when the XSDT holds none or cannot be used; and that a table is passed over when it cannot be reached, is shorter than its own header, has a wrong checksum, is too short to be a MADT, or is listed at an address that needs more than the four bytes an RSDT gives. Under `SANITIZE=1` an entry or a field read as an aligned number is an error, which is what the reader did with an XSDT's entries until 2026-12-27. It is the only test of the XSDT: the emulated PC's firmware gives an RSDT. Run against 15 broken versions (`tests/broken_versions/acpi.py`): the first run missed one (a root table shorter than its header, which the test had made fail its checksum as well); all are caught.
- `make test-sched-io test-syscall-io test-block-async` checks blocked-I/O continuations, deferred cleanup and asynchronous block submission. `test-syscall-io` also has the interrupt books (lines beyond a PC's sixteen, a line beyond the books dropped and said to be, a line the machine does not route to tasks refused before anything is bound) and the first task's three calls: the device list for the holder of `CAP_DEVICES` alone, a capability for a listed device's registers or line and for nothing else (16 refusals), and another task of the built-in image, at an entry inside it, for a task of that image alone. It was run against 23 broken versions of that code (the list is `tests/broken_versions/syscall_io.py`): the first run missed one (the line opened at the controller before the capabilities were checked); all are caught. It also has `SYS_CONSOLE_READ`, against the real console log: the text in several of the kernel's pieces with the position after it, a position beyond the end brought down to it, and the refusals, after each of which neither text nor position has been written (no capability, another task's, one of another kind, one without the right to read, a task that is not root or whose identity is unknown, memory the caller may not write for the position or for the text, no characters asked for, more than 512); 17 broken versions of that are on the list, all caught.
- `make test-boot-image test-boot-qemu` checks fixed disk offsets and boots kernels up to 512 KiB. `test-boot-image` also covers `tools/mkdisk_image.py`, the disk of a machine whose firmware loads the kernel: its layout, its identity sector, and where the ID comes from.
- Run `make test-fs-ring` for the filesystem ring's bounded FIFO and wraparound checks.
- `make test-fs-router-pool` checks all 28 slots, listing fan-out, backpressure, and worker-failure cleanup.
- `make test-ipc-sender` checks the kernel's sender-stamped capability mailbox.
- `make test-notification` checks sticky notifications and mailbox wakeups; `python3 tests/notification_qemu.py --cpus 1 --no-apic` exercises them in a guest.
- `make test-sync-ipc` exercises synchronous IPC queueing, identity stamping, deadlock detection, copy-out failures, and peer cleanup.
- `make test-exofs-shards` checks filesystem geometry, validation, table-copy checksums, access policy, and formatting for `EXOFS003` and legacy `EXOFS002`.
- `make test-pmm` runs the frame allocator against a made-up memory map, twice: with the architecture's RAM window and with one that starts at 2 GiB (`tests/pmm_high`). `make test-memory-map` checks the regions the PC adapter reports from a BIOS E820 table, and their order.
- `make test-fdt` runs the device-tree reader on a tree the test builds token by token (`tests/fdt_builder.h`): paths with and without a unit address, properties, children in order, a node's "compatible" list and the search for compatible nodes, the reservation block, ten wrong header fields, then every one- and two-byte change and every truncation of the blob, read from a copy that ends where the blob does. `make test-riscv-memory-map` runs the RISC-V adapter's memory map on such a tree: the order of the regions, `/reserved-memory` with its own cell counts, the end of RAM, a tree without RAM.
- `make test-ring-races` runs each shared-memory ring's producer and consumer on two threads, 200,000 items each, under clang's ThreadSanitizer (GCC's runtime is not installed here): the console input ring with its handshake, the filesystem's request ring and pool ring, and the disk completion queue; and the console log with two writers at once and a reader, each writer's characters numbered so that one taken before it was written, or after it was written over, breaks the count. The other ring tests run both ends on one thread. It reports a field one end writes and the other reads without an atomic operation, and an index stored or loaded with too weak an ordering, since the slots it was meant to order then race. Eleven changed versions of the headers were all reported: nine plain accesses, among them each of the console ring's three handshake fields made `volatile` again, and two orderings weakened to relaxed. It cannot see an ordering that no plain access depends on, nor whether another CPU's instructions deliver what the code asks for.
- `make test-entropy` runs the kernel's entropy pool (`kernel/stack_chk.c`): SipHash-2-4 against three values from OpenSSL (`openssl mac -macopt hexkey:<32 hex digits> -macopt size:8 -in <8 bytes> SIPHASH`), 4,096 values handed out with and without hardware randomness and all different, the same values from the same boot, a value that is not the pool under the old invertible function, and the canary's zero low byte. It was run against 11 broken versions of the pool code, all caught.
- `make test-virtio-blk` runs the virtio block driver against a model of the device (the memory-mapped transport's registers, one virtqueue, a disk in memory). The model checks each step of the handshake and the shape of every chain it is given (which descriptors, what is writable, no empty piece), can hold requests and return them in any order, and can be told not to answer, to report an error, to return a short read, to leave the status byte unwritten, to return a chain it was never given or the chain of an idle slot, to need a reset, or not to come out of one. Polled and interrupt-driven: 32 reads at the device and the rest waiting, nine-piece reads that run out of data descriptors before slots, the smallest queue, a write that waits for the device to be empty and holds back what follows, its flush, a full FIFO, each refusal of a malformed request, the 3000-tick timeout to the tick, and a device that fails without stopping, whose requests' buffers stay pinned until it has. The test is linked without PIE so that its buffers' addresses are below `PMM_MAX_PHYS`, as a frame's is. It was run against 74 broken versions of the driver (the list is `tests/broken_versions/virtio_blk.py`): the first run missed four (a returned ID that was reduced modulo the slots and not refused, an empty piece, a request one sector too long, a tenth piece), each of which has a case now, the last visible only with `SANITIZE=1`; all 74 are caught.
- `make test-virtio-task-queue` runs the kernel's side of a virtio device that a task drives (`adapters/virtio/virtio_task_queue.c`) and the syscalls for it. The first program has a model of the device (the transport's registers with a check on each step of the handshake, the device's own registers, its queue) and of the task's memory (the frames it holds, each readable or writable, and how often each is pinned). **The model checks, of every descriptor the device is offered, that its address lies in a frame of the task's that is pinned at that moment and writable if the device is to write it, or in the kernel's own frame.** The test covers beginning (the handshake's order, every refusal, one task a device, a kind of device the kernel has no rules for), the device's own registers, requests of the task's own buffers, every way a request is refused with nothing left pinned, a display's commands (each one copied, the addresses the kernel writes, the frames kept pinned until a reset, and thirty ways a task may not tell a display where memory is), a queue that fills and 70,000 requests going round one of each size, a device that hands back what it was never given, and ending: the reset first, a device that does not reset keeping everything, a task that is gone. The second program runs the six syscalls against a stand-in for the queue: which capability they need, that a request and a copied buffer's bytes are read from the task once and passed on as copies, that a length is looked at before anything is copied by it. Its list, `tests/broken_versions/virtio_task_queue.py`, has 146 broken versions, all caught on 2026-12-29; the first run of the first 100 missed 10, half of them checks that only repeated what pinning refuses and were taken out of the code.
- `make test-virtio-kbd` and `make test-virtio-gpu` run each driver's device logic (`adapters/user/drivers/virtio_kbd.h`, `virtio_gpu.h`) **on top of the kernel's own code for the queue**, against the model of its device: the driver's six calls are answered by `virtio_task_queue.c` itself (`tests/virtio_task_queue_under_driver.h`), so the model sees what a real device would. The keyboard's has the handshake's failures, a device that is no keyboard (a tablet, one with every key but Enter, one that answers nothing) left reset with nothing pinned, the key map against Linux's key codes, the console's keys, 40,000 events through queues of 64, 16 and 1, a full ring, and a device or a kernel that fails it. The display's draws text cells and compares the device's screen pixel by pixel with its own drawing, and has a command held, cells that keep changing, rows taking turns, every wrong answer, and a kernel that does not take a command. Their lists have 55 and 56 broken versions, all caught on 2026-12-29.
- `make test-riscv-mmu` runs the RISC-V page tables (Sv39) on host memory, with the paging register and the TLB flushes replaced (`tests/riscv_mmu_host_stubs.h`): what the kernel's root maps and how far, a task's pages and their permission bits, a page mapped twice, an address outside the 39 bits, running out of frames, a kernel table shared with tasks whose accessed bit differs, and which changes flush the TLB. It was run against 22 broken versions of `mmu.c`; the first run missed three (a new table left uncleared, a task inheriting a kernel mapping among the user addresses, an unmap that removed a gigabyte leaf) and has a case for each now. Two more holes were found on 2026-12-27 by the ARM test's list and closed here as well: an address outside the half was only ever tried where its low 39 bits name an unmapped page, so the range check could be taken out of the lookup or of the unmap without the test noticing.
- `make test-trace` runs the flight recorder's ring (`core/trace/trace.c`, which exists only with `-DEXO_TRACE`; the test defines it): events come out oldest first, each with the time and the CPU it was recorded on; a read-out begins with a header that gives the counter's rate and the events lost; nothing is recorded while a read-out is under way, however often the reader finds the ring empty, and recording goes on when it says so; a full ring keeps the newest 4,096 and counts the rest, since the last header and no longer. Its list, `tests/broken_versions/trace.py`, has 18 broken versions, all caught.
- `make test-console-log` runs the console log's ring (`core/console/console_log.c`): what was written is read back, in pieces, with every byte value; a full ring loses nothing and one character more loses the oldest; a reader that is behind is moved up to the oldest character kept and one that is ahead is brought down to the end, and each is told where it got to; nothing is copied beyond what was asked for. The two steps of a write, taking a position and storing the character, are called apart: a reader stops at a position that has been taken and not stored, on a ring never written, a lap later when the slot holds an older character, and at the first character of the boot, and goes on once the store is made; it stops at a slot a later lap has written over. The same across the laps where the one-byte tag is 0 and where it begins again, and after 258 laps written through. Its list, `tests/broken_versions/console_log.py`, has 18 broken versions, all caught. A second list, `console_log_races.py`, runs `make test-ring-races` against five that only two CPUs can show (a slot stored or loaded without an atomic operation, a position that two writers can be given, a reader that ignores the tag), all caught.
- `make test-console-switch` runs what the console task decides (`adapters/user/drivers/console_switch.h`): what each of the 256 byte values does on each console, named and then counted, so that a character is typed to the shell, a console key never is, and nothing typed at the log's window is; the layout of the log's window against a second layout written in the test (every row the text takes, as a terminal would show it) for the cases written out (a line feed at the end, a row that is exactly full, a backspace within a row and at its start, bytes that are no printable character, texts about as many rows as the window) and for 400 texts of every kind of byte; the window's first place and every place Page Up and Page Down take it to, each drawn and compared cell by cell, colours included, with the status row's words and numbers; that laying the text out writes no cell but its characters' and none of the status row, and that nothing is written outside the picture. Its list, `tests/broken_versions/console_switch.py`, has 56 broken versions, all caught on 2026-12-28; the first run missed four, of which two were holes (a row drawn into the status row, which the status row then covered, and a status row with no end) and two changed nothing a test could see and were taken off.
- `make test-tree-devices` runs what a machine with a device tree makes of its virtio transports (`adapters/devicetree/tree_storage.c` and `tree_devices.c`) on a tree the test builds, QEMU's ARM machine in small: transports 0x200 apart, eight to a page, each a model that answers register reads. The kernel's disks: every transport it can read is asked, one whose registers do not start a page included; a disk is kept; a transport outside the device addresses the kernel maps, or where no 32-bit word starts, makes the search incomplete and says so; a disk behind a transport the driver cannot drive is reported; a ninth disk is not examined; the boot disk's interrupt is let through on the line the tree names, served for that line alone and for one disk, not at all for a disk without a line, and a controller that refuses the line leaves the disk polled. The devices for tasks: what answers as a virtio device, is not a disk and can interrupt, in the tree's order, each with its registers' own address and its line. Its list, `tests/broken_versions/tree_devices.py`, has 21 broken versions; the first run missed one, because the test's stand-in for the interrupt controller refused line 0 by itself and so did the search's work for it. Written on 2026-12-27 after two holes were found on ARM: nothing had checked that a disk is kept out of the devices offered to tasks, on either machine. It would have caught the page-alignment mistake of the ARM port's second stage before any boot.
- `make test-aarch64-mmu` runs the 64-bit ARM page tables (`adapters/arch/aarch64/mmu.c`) on host memory, with the root register, the TLB flushes and the place a frame is reached replaced (`tests/aarch64_mmu_host_stubs.h`): the kernel's root of the upper half (the devices as device memory the kernel never executes, each gigabyte of RAM a block at the index of its physical gigabyte, no further than 39 bits reach), a task's space that starts empty, each kind of page and what user mode and the kernel may do with it (the kernel executes no page a task can reach), a device's registers for a driver, a block where a table is expected and an entry of the last level without the page bit, a page mapped twice, an address outside the half, running out of frames, what destroying a space frees, and which changes flush the TLB. Its list, `tests/broken_versions/aarch64_mmu.py`, has 45 broken versions of `mmu.c`; the first run missed the two named above.
- `make test-elf-loader` runs the ELF loader on the host: which pages a two-segment program gets and with which rights, zero fill, 17 images each broken in one way, a failed frame allocation, and headers rewritten between the check and the load.
- `make test-syscall-enter` and `make test-trap-policy` check what a trap does to its task: an ordinary syscall, a blocking one, yield, exit, a caller killed while it waited for the kernel lock; which CPUs the tick interrupts and when it pauses; a fault in user mode. `make test-console-ring` checks the console input ring's two operations, with nonsense indices.
- `make test-syscall-frame` pins the syscall register convention the kernel and the Ring-3 SDK share: number, four arguments, the result and three extra results.
- `make test-tsc` runs the TSC calibration against a simulated PIT channel 2: the shortest of three windows wins, a PIT that never expires and a result outside 50 MHz–20 GHz are refused.
- `make test-fs-power-loss` runs a script of touch, write and rm against the filesystem worker on an in-memory disk, then replays it once for every sector write with power failing just before that sector, with and without tearing it, on both the blocking and the async write path. After each power loss the image must mount and hold exactly the files of the state before or after the interrupted operation.

## Sanitizers and fuzzing

- `make test-<name> SANITIZE=1` builds the same host test with AddressSanitizer and UndefinedBehaviorSanitizer (`HOST_SANITIZE` in the Makefile); the first report ends the test. All 27 targets that build a C program pass. Two failed when this was first run, both faults in the tests: `tests/syscall_io_test.c` gave `spawn_name()` a four-byte string with a length of `UINT64_MAX`, of which the kernel reads 15 bytes, and the two AHCI tests did not link, because the sanitizer keeps the driver's operations table and with it three MSI functions the tests never call (they have stubs that abort now).
- `make fuzz-elf-loader` and `make fuzz-exofs-mount` run a fuzz target for `FUZZ_SECONDS` (60 by default): clang's libFuzzer with both sanitizers. A report fails the target and leaves its input as `build/fuzz/<name>/crash-*`; run `build/fuzz/<name>/fuzz <that file>` to see it again. What a run finds worth keeping stays in `build/fuzz/<name>/corpus`, so runs add up until `make clean`.
  - **ELF loader** (`tests/fuzz/elf_loader_fuzz.c`): any bytes as the image of a program to spawn. Beyond the sanitizers it checks every page the loader maps: page-aligned, inside user space, not the stack page, mapped once, readable, and the entry point on an executable page if the task was started. Seeds: a 192-byte program with no alignment to keep, and the built Ring-3 programs. It needs its dictionary (the address map's boundaries, written from the headers): without it two of the six broken versions below were not found in a minute.
  - **ExoFS mount** (`tests/fuzz/exofs_mount_fuzz.c`): any bytes as the first 17 sectors of a filesystem, which is all a mount reads. Each input is mounted whole and as each of shards 0 to 8, as it is and again with the superblock's and every table copy's checksum made right. It checks that a read stays inside the filesystem and the scratch frame, that every file has a terminated name, lies in the data area and in its shard, holds no more bytes than its sectors and shares neither a name nor a sector with another, and that the whole filesystem mounts exactly when each shard does, with the same number of files. Seeds: one filesystem of each format and shard count (`EXOFS1`, and `EXOFS002` and `EXOFS003` with 1, 2 and 4 shards). Half of its mutations are aimed (`LLVMFuzzerCustomMutator`): they give one inode or `EXOFS1` entry a new position, length or size, from four sectors before the filesystem to four past it, or give an inode another one's name. Of an input's 8,704 bytes only a few dozen say where a file lies, and without the aimed half a file outside its shard's sectors was missed in 3 one-minute runs of 10.
- **What the fuzz targets were shown to find** (2026-12-22), each on a copy of the code with one check removed. ELF loader, all six within 3 seconds: file bytes past the image, program headers past the image, a segment on the stack page, two segments on one page, a segment past the end of user space, an entry point outside any executable segment. ExoFS, eight of nine, each in five runs of five with different random seeds (40 of 40), the slowest 15.4 seconds for the `EXOFS1` one and 5.1 for any other: a file past its shard's end, before its shard's start, in another shard's table, sharing sectors, sharing a name, larger than its sectors, an unbounded name length, an `EXOFS1` file below the filesystem. The ninth, a superblock whose data start is not compared with the format's, was not found and cannot be by these checks: `exofs_compute_shard_bounds()` still refuses a data start inside the tables, so that broken version only accepts filesystems whose data begins later than it should.
- **Speed:** the targets are built at `-O2`: the ExoFS one ran 5,100 inputs a second that way against 2,900 at `-O1` (each input is mounted 20 times, and most of that is the bitwise CRC; with the aimed mutations it runs about 5,750), and the three broken versions that only a sanitizer reports were still caught. The ELF target runs about 108,000 a second, against 36,000 at `-O1`.
- **What they do not cover:** the filesystem worker's requests on a mounted filesystem (`fs_server.c`), which table copy a mount picks (`make test-fs-power-loss` does), and the two read-after-check races, which need a second task.

## Guest tests (QEMU)

- `make test-sharded-img` creates a separate two-shard `build/sharded-os.img` without changing the default or development disk. Boot-test it using `python3 tests/fs_router_qemu.py --cpus 1 --no-apic --normal-build --sharded --image build/sharded-os.img`. Rebuilding this test target can overwrite that test image, so do not store guest data in it.
- `python3 tests/exofs_sharded_qemu.py --cpus 1 --no-apic` additionally tests direct-worker routing, access checks, and persistence across reboot on a temporary image.
- `python3 tests/fs_pool_qemu.py --cpus 1 --no-apic` exercises 28 outstanding requests and a full reply mailbox on a temporary image (use `--cpus 4 --kvm` for SMP).
- After `make`, run `python3 tests/ipc_sender_qemu.py --cpus 1 --no-apic` (or `--cpus 4 --kvm`) to exercise sender reporting in a guest using a temporary image.
- For synchronous IPC, build the kernel, shell, boot stages, and standard user apps, then run `python3 tests/sync_ipc_qemu.py --cpus 1 --no-apic` (or `--cpus 4 --kvm`); the test creates a temporary disk image.
- `python3 tests/exofs_format_qemu.py --cpus 1 --no-apic` (or `--cpus 4 --kvm`) tests `EXOFS003` persistence across a reboot (and that a new table generation was committed), read-only mounting of `EXOFS002` and `EXOFS1` with the image left byte-for-byte unchanged, and rejection of a corrupt superblock and of an image with no valid table copy, using temporary images.
- `python3 tests/clock_qemu.py --cpus 1` (or `--cpus 4 --kvm`) builds with `-DEXO_CLOCK_TEST` and times, on the host, a one-second kernel delay and a one-second polled wait that can only time out; each must take between 0.97 and 1.20 seconds. It restores the normal build.
- `python3 tests/ack_timeout_qemu.py --cpus 1` (or `--cpus 4 --kvm`) boots an image whose shell is replaced by `spinner.elf`, which never answers the capability handshake, and times on the host how long the shell loader takes to give up: its 5-second deadline must take between 0.97 and 1.20 times that.
- `python3 tests/kernel_fault_qemu.py --cpus 1` (or `--cpus 4 --kvm`) builds with `-DEXO_KERNEL_FAULT_TEST`, which faults in kernel mode with the kernel lock held on the first syscall, expects the `KERNEL RING-0 EXCEPTION` report with the faulting address, and restores the normal build.
- **`python3 tests/broken_versions.py tests/broken_versions/<list>.py [word ...]` runs a host test against copies of the code it tests with one thing broken each.** A test that passes proves little until it has been seen to fail. A list names a make target and the broken versions, each a file, a description, a piece of the text as it is and the same piece broken; the runner copies the tree (what git tracks and what is new and not ignored), breaks one thing at a time in the copy and runs the target there as `make <target> SANITIZE=1` prints it, so a list knows nothing of compiler flags and the working tree is never touched. One line for each: `caught` (the test failed, or did not end in 120 s), `MISSED` (the test passed: a hole in the test), `DOES NOT BUILD`, or `NOT FOUND` (the text occurs no longer or more than once: the list is out of date with the code). It runs the test on the unbroken copy first and stops if that fails; the exit status is 0 only if every version run was caught. Words after the list run only the versions whose description has one of them. The lists, all caught on 2026-12-27 (422 broken versions, about a minute for all): `sched_slices.py` 47, `syscall_io.py` 44, `virtio_blk.py` 74, `virtio_kbd.py` 55 (66 since 2026-12-28, with the console's keys), `virtio_gpu.py` 49, `syscall_enter.py` 5, `trap_policy.py` 4, `fs_server_async.py` 16, `fs_power_loss.py` 6, `acpi.py` 15, `aarch64_mmu.py` 45, `tree_devices.py` 21, `trace.py` 18, `console_log.py` 18, `console_log_races.py` 5; since 2026-12-28 `console_switch.py` 56 and `dependencies.py` 18; and since 2026-12-29 `virtio_task_queue.py` 146, with `virtio_kbd.py` at 55, `virtio_gpu.py` at 56, `syscall_io.py` at 55 and `tree_devices.py` at 25 after the drivers moved onto the kernel's queue. The last is a list for a check the build makes of itself, not for a test program (`make check-dependencies`, `tools/check_dependencies.py`, which refuses a tree whose `core/`, `ports/` or `kernel/` includes what it must not): such a list names the check's command (`TEST = "python3 tools/check_dependencies.py"`), and `caught` means the check refused the copy. A broken version that changes nothing a test could see does not belong on a list: one was written and taken off (keeping the worker's directory snapshot when nothing is in flight; the snapshot is still right). Nor does one on the wrong list: what a client is told cannot be seen by the power-loss test, where the power is gone before any reply. Add to a list when code its test covers is added. The runner itself was checked with a list of one of each verdict. It is not part of `tests/regression.sh`. Until 2026-12-27 each list was a script of its own, with its own copy of the compile command, kept outside the repository.
- **`python3 tests/ipc_bench_against.py <revision>` measures this tree's syscall and IPC microbenchmark against another revision's** (`main`, a tag, a commit), which is what a change to the syscall path is measured with before it is committed. It checks the revision out in a directory of its own and builds it there, builds this tree here, stops if either build fails or carries a test flag, boots the two in turn (`--rounds`, default 2, of `--runs` boots, default 4, at each CPU count), and prints the table of `tests/ipc_bench_compare.py`. The logs are kept under `benchmark-results/against-<commit>-<time>/`. About two minutes. Each build is measured by its own copy of the benchmark script. Arguments it does not know go to `tests/ipc_bench_qemu.py` (`--cpus 1`). Until 2026-12-27 this was done by hand each time.
- `make test-sched-slices` checks who runs when, with the real capability table behind the scheduler (`tests/sched_slices_test.c`): one slice each is round robin, two slices are two turns, a sleeping holder is passed over, a task without a slice has no turn and does not keep the tick, two CPUs never run one task, a device interrupt does not end a turn, a slice follows its capability (granted on, never duplicated, free when revoked or when its holder is killed), the round is made again under a walk that goes on from the same slice, a directed yield lends a turn without moving the round and is refused for a target that cannot run, a stranded task is named once, the listing counts slices, and the tick's word to another CPU ends a turn begun before the tick and spares one begun after it. It was run against 47 broken copies of the scheduler and the capability code (the list is `tests/broken_versions/sched_slices.py`): the first run of 34 missed two (a task yielding to itself, an idle CPU ticked for a task that has a CPU); all are caught. `make test-syscall-io` has the pool's call (a slice for the holder of the pool and nobody else), `test-syscall-enter` the directed yield's result, `test-trap-policy` that a stranded task is looked for when the tick is paused and only then.
- `python3 tests/time_slice_qemu.py --cpus 4 --kvm` (or `--cpus 1 --no-apic`, or `--cpus 4`; with `ARCH=riscv64`, `--cpus 1` or `4`) runs `tests/time_app.c` on the normal build: a program the shell gave one time slice starts three copies of itself, which get none, and lends them its turns with a directed yield, three to the first for every two to the second and one to the third, for 20 rounds. The copies count in shared memory and the counts must be 3:2:1 within a quarter. Measured 2026-12-27: at 1 CPU under TCG 3.00 : 2.00 : 1 (247,999,219 : 165,315,921 : 82,732,607); at 4 CPUs under KVM 2.97 : 1.96 : 1 and 2.77 : 1.85 : 1, under TCG 3.22 : 2.10 : 1. On several CPUs the workers run at the same time on different CPUs, and two things about the program itself had to be right before the numbers meant anything: each worker's counter has a cache line to itself (side by side they slowed each other fivefold and read 3.9 : 2.4 : 1), and what remains off 3:2:1 at 4 CPUs is the measurement's edges, a worker still running when the counts are read. Before the kernel's fix for a turn begun just after a tick (`sched_reschedule()` in `core/sched/sched.c`) the same program counted 2 : 1 : 1 at 4 CPUs. It is the exokernel paper's own experiment (`reference/cpu-time.md`). The program also checks that it holds exactly one slice and its copies none, that a slice cannot be taken without the pool, and that a yield to itself or to a task that does not exist is refused. Last it starts a fourth copy and lends it nothing: the suite requires the kernel's `can run but holds no time slice` line for it, the shell's `ps` to show the shell's own slice, and `kill` to end the stranded task.
- `python3 tests/user_fault_qemu.py --cpus 4 --kvm` (or `--cpus 1 --no-apic`) runs `tests/fault_app.c`, which writes to an address only the kernel has mapped, and expects the `FAULT CONTAINMENT` report, the program not to continue, and the shell to list files and start another program afterwards. It is the only suite that makes a task fault; the others only check that the report is absent.
- A machine without a display: `make EXTRA_CFLAGS=-DEXO_NO_DISPLAY_TEST`, then `python3 tests/fs_router_qemu.py --cpus 4 --normal-build --no-display --kvm` (or `--cpus 1 --no-apic`), then `make` to restore the normal build. On that build the PC lists no display among its devices, so init hands the shell loader none; the suite requires the shell's `No display on this machine; console output only.` line and then runs the whole router test through the console. Without `--no-display` the runner fails if that line appears, so every router suite also checks that a PC still gets its display.

Add `--show-serial` to `tests/fs_router_qemu.py`, or to any suite that forwards its arguments to it (`sync_ipc_qemu.py`, `fs_pool_qemu.py`, `exofs_sharded_qemu.py`, ...), to copy the guest's serial console to stderr while the test runs. Without it the console is printed only when a run fails.

- `python3 tests/idle_qemu.py --cpus 4 --kvm` (or `--cpus 1`, TCG, `--ahci`) boots to the prompt, leaves the guest idle and measures the host CPU time of each QEMU vCPU thread. It fails if any guest CPU uses more than 5% of a host CPU, which is what a task polling in a `sys_yield()` loop causes. It also prints each guest CPU's wake-ups per second (how often the host scheduled its vCPU thread); `--max-wakeups N` fails the run if any CPU exceeds N; with the tick paused when idle, every CPU measures 0. That count is meaningful only with `--kvm`: under TCG it mostly reflects QEMU's own threads.

## RISC-V

`python3 tests/riscv_boot_qemu.py` builds the RISC-V system (`make ARCH=riscv64`) and boots it on QEMU's `virt` machine under TCG, with one CPU and with four: about 70 seconds, 73 boots and eight builds. It needs `fdtput` (the `dtc` package) for one of them. It types at the shell through the guest's serial port, which is QEMU's standard input, or, in the boots that attach a virtio keyboard, by pressing keys through the emulator's monitor (`sendkey`, 50 ms a key, which is half of the suite's time). It fails on the two alarm texts, on `not written yet` and on a task that exits with a non-zero status, and leaves the normal RISC-V build in place. What it checks:

- **The boot**, with 64 MiB, 128 MiB and 2 GiB of memory: console, CPU, paging on, clock rate, one virtio disk, `Boot disk selected`, the disk switched to interrupts (`Backend: virtio-blk-irq`), the shell loader, the first request the disk's interrupt completed (`IRQ completion observed`), the shell without a display, the name service, the filesystem worker and the router, and the prompt. The 2 GiB boot is the one that found the device tree outside the kernel's mappings.
- **Whose console it is**, 2 boots, each with the emulator's record of every trap (`-d int`), in which a call into the firmware is a line of its own. On the machine as it is, a boot to the prompt printed 1,561 bytes after the kernel's banner and called the firmware 5 times: the kernel writes the serial port itself (the case requires fewer than one call for ten bytes). On the same machine with its serial port renamed in the device tree to a kind the firmware knows and the kernel does not (`ns16550`, with `fdtput` on the emulator's own tree), the kernel must print `Console: the firmware's`, come up, with a keyboard for its input, and the record must hold at least a call for every byte (1,804 for 1,591). The same tree without a keyboard leaves init no device to type the console on: it must say so (`[init] FATAL`), start nothing, and not end.
- **Which disk is the boot disk**, 12 boots: the boot disk among three others and with all eight transports in use; no match for no disk, another ID in the identity sector, an ID one digit off, the right ID behind a damaged magic, a blank disk, and a disk with no identity sector whose *filesystem* carries the very ID asked for; `Ambiguous` for two disks with the ID; and a refusal (`Incomplete boot disk discovery`) for a disk too small to hold a filesystem, a disk whose reads fail (QEMU's `blkdebug`), and a disk behind the legacy transport.
- **That the filesystem is not the kernel's**, 2 boots: a disk formatted `EXOFS002` with the right identity is chosen, mounted, read from and refuses a `touch` as read-only; the boot disk with one bit of its superblock changed is still chosen by the kernel, and it is the shell's filesystem code that refuses it.
- **The kernel's verdict on eight argument strings**: `No matching boot disk` when `boot_vol=` names a volume, `Invalid boot volume identity` when it is absent, all zero, of a wrong length, not hexadecimal, or the tail of another word.
- **A session at the shell**, at 1 and 4 CPUs: `help`, `ls`, `cat readme.txt`, `run hello.elf` (its own lines and its exit), `touch`, `write`, `cat`, `rm` and `cat` again on one file, then `bg spinner.elf`, a task that never yields, during which the shell must still answer and the spinner must still get its turns.
- **A written file after a restart**, at 1 and 4 CPUs: written on a disk that keeps its writes, read back by a second boot of the same disk.
- **The disk's two ways of working.** The session and the restart above first require `Backend: virtio-blk-irq` and, by the prompt, `IRQ completion observed`. Both run again, at 1 and 4 CPUs, on a build with `-DEXO_BLOCK_POLL_ONLY`, where the backend must be exactly `virtio-blk` and that line must never appear: this is the polled transfer a task's request takes, with the kernel lock dropped. A kernel that never completed the disk's line at the interrupt controller stopped at the shell loader's first read and failed the session (tried 2026-12-23).
- **The keyboard**, at 1 and 4 CPUs, with `-device virtio-keyboard-device`: init's `Console input: virtio_kbd` line, then the whole session above typed on it, a file name that needs Shift for a letter and for a sign included (`Up_1.txt`), and the idle check, which also shows that a key wakes the shell. Without the device the same lines require `Console input: uart_driver`. One boot attaches a `virtio-tablet-device` alone: the driver must say that the input device is not a keyboard, and no prompt may appear. A driver that never let its interrupt line through again typed one character and failed the session (tried 2026-12-23).
- **The display**, with `-device virtio-gpu-device`, at 1 CPU typed on the keyboard and at 4 typed through the serial port: init's `Display: virtio_gpu` line, no `No display on this machine` from the shell, and then the screen itself. The suite takes the emulator's picture of the screen (`screendump`), reads it back into 25 rows of text cell by cell with the driver's own font (a cell that is no character of the font fails), and requires exactly what the shell printed on the serial console since a `clear`, laid out by the shell's rules: one row after the clear; `cat readme.txt`, whose second line is longer than a row and wraps; then six more commands, which print past the end of the screen and scroll it. The idle check with a keyboard also attaches the display.
- **Exit**, 2 boots: the shell's `exit` on the serial port's boot and on one with a keyboard and a display. The input driver and the display driver must end cleanly after the shell, without the shell's warning that it could not wake the input driver, and the display must no longer show the shell's picture (its driver reset the device). The serial boot failed this until the shell's wake-up capability carried the grant right.
- **Idle**, at 1 and 4 CPUs: at the prompt the emulator may use at most 5% of one host CPU over three seconds (it uses 0.0%), and a key still wakes the shell.
- **Tasks on several CPUs**: three spinners on four CPUs must keep at least 2.5 host CPUs busy (they keep 2.99). The emulator runs each guest CPU on a host thread, so this is what tells four CPUs that run tasks from one that runs them all; a kernel that lost the reason for its cross-CPU interrupt passed everything else and used 1.02.
- **No physical address used as a pointer**, on two builds with `-DEXO_RAM_ALIAS_TEST`, one of them also `-DEXO_BLOCK_POLL_ONLY`: the kernel's line that RAM is unmapped at its own addresses, then the shell session and the restart at 1 and 4 CPUs, and on the interrupt-driven build a session on the keyboard and the display's screen comparison. Nothing is asserted about pointers: a wrong one is a kernel fault, on which every boot fails. Tried with a cast in place of `arch_phys_ptr()` in the capability code, in the ELF loader and for the disk's bounce buffer: each faulted, the last on the polled build only. The regression also runs the router, user-fault, pool, sharded, synchronous IPC and notification suites on the first of those builds.
- **A fault in the kernel**, at 1 and 4 CPUs, on a build with `-DEXO_KERNEL_FAULT_TEST`, which makes the first syscall write to an unmapped address with the kernel lock held: the report under `KERNEL RING-0 EXCEPTION`, and nothing printed after it.
- **Messages between CPUs**, on a build with `-DEXO_MAILBOX_TEST` at 4 CPUs: `[MAILBOX TEST] PASS`, then the prompt.
- **The kernel clock**, on a build with `-DEXO_CLOCK_TEST`: two one-second waits timed against the host.

The boot and the session were also run 300 times at 4 CPUs and 300 times at 2 on 2026-12-23, by a loop over the suite's own functions: 600 of 600 passed.

**The PC's suites on the RISC-V machine.** Put `ARCH=riscv64` in the environment and a suite builds its test programs for RISC-V, takes its files from `build/riscv64/`, makes its image with `tools/mkdisk_image.py` and boots QEMU's `virt` machine with a virtio disk, keyboard and display (`tests/qemu_board.py`); it types on that keyboard as it types on the PC's. Under TCG only, so `--kvm`, and every option about a PC's hardware, is refused. These pass (2026-12-23), at the CPU counts the regression runs them with:

```
ARCH=riscv64 python3 tests/fs_router_qemu.py --cpus 4 --normal-build      # and --cpus 1; add --no-display
ARCH=riscv64 python3 tests/user_fault_qemu.py --cpus 4                    # and --cpus 1
ARCH=riscv64 python3 tests/fs_pool_qemu.py --cpus 4                       # and --cpus 1
ARCH=riscv64 python3 tests/exofs_sharded_qemu.py --cpus 4                 # and --cpus 1
ARCH=riscv64 python3 tests/sync_ipc_qemu.py --cpus 4                      # and --cpus 1
ARCH=riscv64 python3 tests/notification_qemu.py --cpus 4
ARCH=riscv64 python3 tests/ipc_sender_qemu.py --cpus 4
ARCH=riscv64 python3 tests/idle_qemu.py --cpus 4                          # and --cpus 1
make ARCH=riscv64 EXTRA_CFLAGS=-DEXO_FS_CRASH_TEST && ARCH=riscv64 python3 tests/fs_crash_qemu.py --cpus 4
make ARCH=riscv64 EXTRA_CFLAGS=-DEXO_PRIVACY_TEST && ARCH=riscv64 python3 tests/ipc_sender_qemu.py --privacy --cpus 4
make ARCH=riscv64                                                         # the normal build again
```

With `--no-display` the RISC-V machine is started without its display, where the PC needs a build that withholds it. `idle_qemu.py`'s wake-up count means nothing under TCG, as on the PC. Not run on RISC-V: the suites about AHCI, IDE and the PC's boot loader, `boot_select_qemu.py` and `exofs_format_qemu.py` (which put PC images together themselves; `tests/riscv_boot_qemu.py` has the RISC-V cases for both), `shell_exit_qemu.py`, `kernel_fault_qemu.py` and `clock_qemu.py` (the same), and the benchmarks.

**The microbenchmark on RISC-V counts instructions.** `ARCH=riscv64 python3 tests/ipc_bench_qemu.py` (after `make ARCH=riscv64`) runs the syscall and IPC microbenchmark on the RISC-V machine. There is no KVM for it on this host, and time under an emulator measures the emulator, so the runner has QEMU count the guest's time by the instructions it executes (`-icount shift=7`: 128 ns an instruction) and converts what the program read from its counter (the `time` CSR, 100 ns a tick) into instructions. The numbers are the length of each path, firmware included where a path calls it. They are the same on every boot, so one run compares two kernels exactly; they say nothing about time on a real CPU. `tests/ipc_bench_compare.py` refuses logs that are not all in one unit. Measured on 2026-12-23 (three boots, each median the same in all three):

| Operation | Instructions, median | p99 |
| :--- | ---: | ---: |
| `empty` (two readings of the counter) | 3 | 3 |
| `getpid` | 789 | 80,246 |
| `wait_any` | 976 | 2,204 |
| `cap_send_recv` | 2,870 | 4,098 |
| `doorbell` | 6,851 | 7,485 |
| `sync_ipc` | 8,541 | 9,770 |

A p99 far above its median is a sample the 10 ms tick fell into: at 128 ns an instruction a time slice is 78,000 instructions. Two things about the emulator. Its `sendkey` holds a key by a timer on the guest's clock, and under instruction counting that clock stands still while the guest idles, so the next key waits behind the first for seconds; `tests/fs_router_qemu.py --icount` therefore types with press and release events (`input-send-event`), which have no timer. At a stalled key the keyboard's device had no interrupt pending, the interrupt controller none, and the CPU was idle: the key had not reached the device, and 400 keys sent as events all arrived, twice (2026-12-23). And only 1 CPU is measured: at 4 CPUs under instruction counting the shell's own 5-second wait for the filesystem worker runs out in about half of the boots at this rate (3 of 6, and 5 of 6; none of 6 at 1 ns an instruction, 1 of 6 at 8 and at 32). The guest's clock then advances with every instruction any CPU executes, the wait polls, and the disk is served in the host's time. It is a timed wait expiring, not a hang: every CPU is idle afterwards. Why 1 CPU never fails is not established. The disk benchmarks (`fs_bench_qemu.py`, `fs_bench_mixed_qemu.py`) are not run on RISC-V: under TCG a request's latency is the host's and the emulator's, in whatever unit.

Not covered: a boot without `/chosen/rng-seed` or without a device tree, which QEMU's machine always supplies; a hart that does not start; the display's flush, which the emulator's picture of the screen cannot tell from a transfer (the host test counts them); a GPU with no screen enabled; a keyboard and another input device together (which of them the device tree lists first has not been looked at); the serial port's receiver with a keyboard attached, which is not served; a disk that fails or times out while tasks use it (the host test has those cases; no boot injects one after the disk is on interrupts); how many requests the device really holds at once; and anything that depends on RISC-V's weaker memory ordering, which QEMU on this host does not reproduce.

## 64-bit ARM

`python3 tests/aarch64_boot_qemu.py` builds the ARM system (`make ARCH=aarch64`) and boots it on QEMU's `virt` machine under TCG, with one CPU and with four: about 30 seconds, 33 boots and six builds. It types at the shell through the guest's serial port, which is QEMU's standard input. It fails on the two alarm texts, on `not written yet`, on `SECURITY PANIC` and on `[BOOT] FATAL`, and leaves the normal ARM build in place. Its other disks are made as the RISC-V suite makes them (`make_disk()`, imported from it). What it checks:

* The boot, line by line, to the prompt, on `-cpu max` with 256 MiB, 64 MiB and 2 GiB of memory (more than the gigabyte the kernel manages): the banner, printed from the upper half of the address space through the PL011 the device tree names; the CPU's ID register; PAN on; the kernel's own page tables; the counter's rate (1 GHz, `0x3E8` ticks a microsecond); one virtio disk found and selected; one CPU; the disk on interrupts (`virtio-blk-irq`, and an interrupt seen to complete a request); the console's input on `pl011_driver`; no display; the router ready; the prompt.
* The same on `cortex-a72`, an ARMv8.0 CPU: the kernel says the CPU has no PAN, and the counter runs at 62.5 MHz (`0x3E`).
* The flat kernel behind a Linux image header, which QEMU then starts as a boot loader of that protocol does, with the device tree at an address of its own choosing passed in `x0`. The tree is then not at the start of RAM, so a kernel that ignored `x0` finds none. The header's offset is chosen so that the kernel lands where it was linked to load; QEMU accepts an offset that is no multiple of 2 MiB, which the protocol does not promise of other loaders.
* A shell session typed through the serial port: `help`, `ls`, `cat`, a program run to its end, a file created, written, read and removed, and a task that never yields started in the background while the shell goes on answering and the task still gets its turns.
* The boot on 2, 4 and 8 CPUs, and on four `cortex-a72` ones: every CPU the machine has is online, and the kernel says nothing of one it could not start. The shell session again on four CPUs.
* Three tasks that never yield, on four CPUs: together they keep at least 2.5 host CPUs busy (2.98 measured), so each has a CPU of its own, and the fourth still serves the shell. It is the check the RISC-V suite has.
* Idle at the prompt, with one CPU and with four: for three seconds the emulator uses under 5% of a host CPU and the guest takes no interrupt on any CPU (counted in the emulator's record of exceptions, `-d int`); a key then still wakes it.
* `exit` at the shell: the shell and its input driver both end cleanly.
* Which disk is chosen. The rule and the identity sector are shared code, and the RISC-V suite has every case of them; what is ARM's is where the disks are, 32 transports 0x200 apart, eight to a page, filled from the last one down. No disk; a disk with another ID; the boot disk among three others; eight disks with the boot disk attached last, which puts it behind the one transport of the eight that starts a page; two disks with the boot volume's ID (`Ambiguous`); nine disks, one more than the kernel keeps apart, with the boot disk among the eight it examines (refused: the ninth was not examined); a disk behind the legacy transport (refused). A refused boot must print nothing after its refusal.
* The kernel's arguments with and without `boot_vol=`. The malformed cases are in the RISC-V suite.
* Entered at EL2 (`-machine virt,virtualization=on`) and at EL3 (`secure=on`): the one line `[BOOT] FATAL: entered above EL1; this kernel runs at EL1 only.` and nothing before or after it.
* A build with `-DEXO_BLOCK_POLL_ONLY`, on one CPU and on four: the backend stays `virtio-blk`, no disk interrupt is seen, and the whole shell session runs on the polled disk, the one place the kernel lock is dropped.
* A build with `-DEXO_KERNEL_FAULT_TEST`, on one CPU and on four: the first syscall writes to an unmapped kernel address with the kernel lock held, and the kernel reports `KERNEL RING-0 EXCEPTION`, a data abort in the kernel at that address, and halts; every other CPU stops too.
* A build with `-DEXO_MAILBOX_TEST` on four CPUs: the kernel's own test of one CPU calling another, each of the other three answering every message, without the kernel lock.
* A build with `-DEXO_CLOCK_TEST`, on both CPU models: a one-second delay and a one-second timed-out wait, each timed on the host, between 0.97 and 1.20 seconds.

**Tried on broken code.** Nine broken copies of the last stage's code, the other CPUs: eight caught. A started CPU that does not set up its side of the interrupt controller, a CPU that never calls another, a call to reschedule taken and dropped, and a call never said to be served all leave three busy tasks on one host CPU where the suite wants 2.5; started CPUs sharing an idle stack, the firmware asked for the wrong function, a started CPU that leaves the lower half closed, and a mailbox message never served fail in their own places. Missed: a frame resumed "without the lock" that gives the lock up all the same. That path is taken only for a mailbox message, which only the mailbox test build sends, at boot, when no CPU holds the lock; so that it leaves the lock alone is read from `trap_entry.S`, not tested, here or on RISC-V. Before those, nine broken copies in the first two stages (`x0` ignored, the EL1 check removed, the counter's rate doubled, PAN never turned on, RAM left out of the upper half's table; a transport required to start a page, an unexamined transport not counted against the boot, a legacy disk not counted, the kernel's own root built without RAM), and ten for the third stage. Of those ten the suite caught seven as it stood: the user-access window emptied (PAN then refuses the kernel's first write to a task's memory: a permission fault at the task's address, reported as a kernel fault), a task's interrupt line not held back, a served line not let through again, a tick that does not ask for the next, a task started with interrupts masked, an interrupt never said to be served, a PL011 receiver that never interrupts. It missed three. A paused tick that went on ticking used too little host CPU to see: the idle check now counts interrupts (296 in three seconds on that copy, none on the kernel). Shared lines not sent to the boot CPU make no difference on a machine with one CPU: the boot on four CPUs is there for it. The third is still missed and is not a hole that can be closed yet: no program built for ARM reads the CPU's counter from user mode (only the benchmarks do), so a kernel that forbids it passes.

The first run of those ten was worthless, and looked like a triumph: ten of ten caught, every one with the same reason. The copies shared a build directory, a restored source file kept its old time, and `make` rebuilt nothing from it, so nine copies ran the first one's breakage. A list of results that all read alike is looked at before it is believed. Copies are now restored by content with the time of now, and the unbroken copy must pass before the first and after the last.

`make test-aarch64-mmu` (below, with the host tests) covers the page tables themselves.

**The PC's suites on ARM.** With `ARCH=aarch64` in the environment the suites boot the ARM machine through the same runner (`tests/qemu_board.py`: `-machine virt -cpu max`), typed on a virtio keyboard with a virtio display attached, each device's driver a task that is handed the page its registers share with the disk's. With `--cpus 1` or `--cpus 4`, as on RISC-V (`tests/regression.sh` runs 21 of them); at one CPU:

```
ARCH=aarch64 python3 tests/fs_router_qemu.py --cpus 1 --normal-build
ARCH=aarch64 python3 tests/fs_router_qemu.py --cpus 1 --normal-build --no-display
ARCH=aarch64 python3 tests/user_fault_qemu.py --cpus 1
ARCH=aarch64 python3 tests/time_slice_qemu.py --cpus 1
ARCH=aarch64 python3 tests/fs_pool_qemu.py --cpus 1
ARCH=aarch64 python3 tests/exofs_sharded_qemu.py --cpus 1
ARCH=aarch64 python3 tests/sync_ipc_qemu.py --cpus 1
ARCH=aarch64 python3 tests/notification_qemu.py --cpus 1
ARCH=aarch64 python3 tests/ipc_sender_qemu.py --cpus 1
ARCH=aarch64 python3 tests/idle_qemu.py --cpus 1
make ARCH=aarch64 EXTRA_CFLAGS=-DEXO_FS_CRASH_TEST && ARCH=aarch64 python3 tests/fs_crash_qemu.py --cpus 1
make ARCH=aarch64 EXTRA_CFLAGS=-DEXO_PRIVACY_TEST && ARCH=aarch64 python3 tests/ipc_sender_qemu.py --privacy --cpus 1
make ARCH=aarch64
```

All twelve passed on 2026-12-27 at one CPU, in about two minutes together, and ten of them at four CPUs (the worker-crash and privacy builds were not run at four before the group's regression). Five broken copies of this stage's code were tried against them and against `make test-dma-pin`: binding a device's registers without finding their page, the keyboard's driver and init each taking the page's start for the registers (all three caught); the display's driver doing the same, and a disk offered to tasks as a device (both missed). The display's driver, unable to find its device, said so and ended with an error, and the boot went on to a prompt with a display nobody drew: the runner now fails on a task that ends with an error before the prompt (`exited with non-zero status`), on every machine, as the RISC-V suite always has. The disk among the devices changes nothing a boot shows, because init passes over a device it has no driver for: `make test-tree-devices` is there for it. A boot of this machine under the emulator takes about a third of a second, where the RISC-V machine first runs its firmware: the worker-crash suite, which types nothing, is done in 0.3 seconds, and was checked against its console the first time it passed that fast.

Not covered: a CPU that does not start, which the emulator's always do; the frame resumed without the lock, as said; reading the counter from user mode, as said; the display's picture, which only the RISC-V suite reads back from the screen; a real PL011 that firmware left disabled (QEMU's sends whether enabled or not); a line that signals by an edge on a controller that expects a level, or the other way round (how a line signals is left as the controller has it, and only QEMU's devices have been tried); a device tree above RAM's first gigabyte (the boot stops for want of a tree); the instruction cache, which QEMU does not model; any CPU or loader but QEMU's.

## Before and after

A change that should change nothing (a file moved, a function renamed, code shared between two machines) is checked by running the same commands on the commit before it and on the working tree, and comparing what they print:

```
git archive HEAD | tar -x -C <scratch>/before     # the commit before, untouched, with its own build directory
(cd <scratch>/before && <the commands> > before.log 2>&1)
<the commands> > after.log 2>&1                    # then the working tree: never both at once
```

One side after the other, because the suites time the guest's clock against the host's. Compare the two logs with the times masked, and the kernel's size (`size build/.../kernel.elf`). Two things differ between any two runs of the RISC-V suite and mean nothing: the lines that quote the disk's volume ID, which is random in every build, and the count of calls into the firmware during a boot (5, 6 or 7 on one kernel, from one boot to the next). A difference that is not one of those is explained before the change is committed, by repeating that one check on each side, not by running the suite again. The result goes into the commit message and, for a port, into its note under `reference/`. First done on 2026-12-27 (`reference/aarch64-port.md`, "Before and after").

## The flight recorder

A kernel built with `-DEXO_TRACE` records what it does (`core/trace/trace.h` says what, and the rule its hooks keep). To look at a running system:

```
make EXTRA_CFLAGS=-DEXO_TRACE          # or with ARCH=riscv64, ARCH=aarch64
make run                               # at the prompt: trace
python3 tests/trace_report.py serial.log    # a saved console's last read-out: checked, and who ran where
make                                   # the normal build again
```

`trace` at the shell prints the record on the console, one event a line, six hexadecimal numbers (time, CPU, type, task, two values), between `[trace] begin` and `[trace] end <count>`; on the display it says only how many. The first line is the header: the counter's ticks in a microsecond, and how many events were overwritten before anyone read them. Recording stops while it prints, so a read-out does not hold its own printing. The ring is 4,096 events: with a task that never yields making 1,300 syscalls a second, that is about one second.

`python3 tests/trace_qemu.py --cpus 4 --kvm` is the test (on the trace build; with `ARCH=riscv64` or `ARCH=aarch64` and no `--kvm` on the other machines; about 10 seconds). It reads the recorder out three times. Every read-out must be a history that can have happened (`check()` in `tests/trace_report.py`): times never run backwards in the ring's order; a CPU's switch names as the task before the one its last switch put there; no task is on two CPUs; a task's syscalls, stamps and replies are recorded on the CPU that runs it; a return follows the entry of the same call. After a client and a server have exchanged synchronous messages (`tests/sync_cli_app.c`), every reply answers a message that was delivered and still waited on, and a sender waits on one message at a time; a wait that the other side ends with an error is an event of its own. Beside a task that never yields, the read-out holds what `tests/trace_app.c` did, event for event: three stamps, five `getpid` calls between the first two that return its own ID, a yield that has no return, a read of the recorder that is refused because the program holds no right to inspect tasks, and its exit; and about a hundred ticks a second, all on the boot CPU, at least one interrupt for a driver, and a capability put in a mailbox. Then it prints the report.

Tried on 21 broken copies of the hooks, the two syscalls and the shell's command, on the PC under KVM: all 21 caught, each by the check that is about it (a return not recorded, or recorded with an argument for its result; an entry not recorded, or recorded as another task's; the recorder read without the right; the recording never going on, or going on at every read; a stamp recorded as nobody's, or with its tag and value changed round; a CPU going idle, or a task put on one, not recorded; a switch that names the wrong task before; no tick, no interrupt, no mailbox event; a delivery, a reply or an ended wait not recorded; a delivery with sender and receiver changed round; the shell printing fields in the wrong order, or reading once and stopping). The first run of the suite found three things, none of them in the kernel: a message is delivered in the receiver's call when its sender had to wait, so that event is not always on the sender's CPU; a sender's wait can end with an error and no reply, which was not recorded and is now; and reading the ring out took half a minute on a PC under KVM, because the shell drew and scrolled every line on the display, where each write to the screen's memory leaves the guest. The lines go to the console alone now, and a read-out takes about a second.

Not covered: a hook in a place that does not hold the kernel lock (there is none; the rule is in `core/trace/trace.h`); events from the disk's own interrupt, which a driver in the kernel serves and which is not recorded; the read-out of a ring that wraps while it is being read, which cannot happen because recording is stopped.

## The console log

The kernel keeps the last 16 KiB of text its console was given, in every build (`core/console/console_log.h` has the rules). `log` at the shell prints it on the console between `[log] begin` and `[log] end <printed> <missed>` (two hexadecimal numbers: the characters printed, and the characters the console had been given before them that the log no longer held). The kernel gives the log to root only, and the shell at its prompt is an ordinary user, so there `log` answers `log: refused.` and prints nothing else.

```
make EXTRA_CFLAGS=-DEXO_CONSOLE_LOG_TEST && python3 tests/console_log_qemu.py --cpus 4 --kvm && make
make ARCH=riscv64 EXTRA_CFLAGS=-DEXO_CONSOLE_LOG_TEST && ARCH=riscv64 python3 tests/console_log_qemu.py --cpus 4 && make ARCH=riscv64
```

`tests/console_log_qemu.py` is the guest test (about 10 seconds; with `ARCH=aarch64` too). In the test build the shell runs `log` once while it is still root, just before it drops its privilege. The test takes every byte the serial port carried from the machine's start, and requires what the command printed to be exactly the text from the kernel's first character to the moment the command began, with the carriage returns the console adds taken out, the count the command gives to be the count printed, and nothing missed. Then it types `log` at the prompt and requires the refusal, and no read-out. On 2026-12-27: 1,279 characters on the PC at four CPUs and 1,037 at one, 1,470 on RISC-V, 1,158 on ARM, each byte for byte.

### A device's queue, misused on purpose

A virtio device's registers and queue are the kernel's, and a driver names a request's memory by where it lies in its own address space (`ports/outbound/device_queue.h` says why and how). A build with `-DEXO_QUEUE_ATTACK_TEST` has init hand the queue of a second GPU to a task that tries to make the device read or write memory it was never given:

```bash
make ARCH=riscv64 EXTRA_CFLAGS=-DEXO_QUEUE_ATTACK_TEST && ARCH=riscv64 python3 tests/queue_attack_qemu.py --cpus 4 && make ARCH=riscv64
make ARCH=aarch64 EXTRA_CFLAGS=-DEXO_QUEUE_ATTACK_TEST && ARCH=aarch64 python3 tests/queue_attack_qemu.py --cpus 4 && make ARCH=aarch64
```

`tests/queue_attack_qemu.py` (about 5 seconds) starts the machine with a second GPU and requires the task's line, `[QUEUE ATTACK TEST] PASS: 16 attempts refused, 2 commands in order taken`, and the shell's prompt. The sixteen: the device's answer written to memory that is not mapped, to memory named by its physical address, to the task's own code, to a frame it may only read, past the end of a frame; the command that tells a GPU where memory is, in a buffer of the task's own with an address of its choosing, split over two buffers, with an entry the kernel was not asked to write, with an entry a megabyte long, naming a frame the task may only read or memory that is not mapped; a command the kernel does not know; an address in a command that names no memory; and the capability mapped, copied, or stood in for by another. Two commands in order, before and after, must go through, so a kernel that refuses everything fails; and init must be refused the device's registers. A PC has no such device.

Tried on five kernels with one protection taken out (2026-12-29): a display's command allowed in a buffer of the task's own, an entry longer than its frame, a buffer the device writes pinned as one it reads, and a command the kernel does not know let through were each caught; with more of a command allowed in a second buffer the test still passes, because nothing gets through: the count and the length of that command stop a split by themselves.

**What a request costs.** With `-DEXO_QUEUE_COST` as well, on RISC-V, `--icount` has the emulator count the guest's time in instructions, and the task times the call that puts a request in and the call that takes it back:

```bash
make ARCH=riscv64 EXTRA_CFLAGS="-DEXO_QUEUE_ATTACK_TEST -DEXO_QUEUE_COST" && \
    ARCH=riscv64 python3 tests/queue_attack_qemu.py --cpus 1 --icount && make ARCH=riscv64
```

5,598 instructions to put a request in and 3,291 to take it back, the same on three boots (2026-12-29); a synchronous IPC round trip is 8,943 on that machine, measured the same day. Before the queue was the kernel's, a driver paid nothing in the kernel for a request.

### The consoles on the display

On a machine with a display F12 shows a window on the console log and F12 again or F10 shows the shell's console (`adapters/user/drivers/console_task.c` says how, `README.md` has the keys). It is the normal build: nothing is built for the test.

```bash
python3 tests/console_switch_qemu.py --cpus 4 --kvm
ARCH=riscv64 python3 tests/console_switch_qemu.py --cpus 4
ARCH=aarch64 python3 tests/console_switch_qemu.py --cpus 4
```

`tests/console_switch_qemu.py` is the guest test (about 6 seconds on the PC under KVM and on RISC-V). It types on the guest's keyboard and reads the display back from the emulator (`tests/guest_screen.py`): a PC's text cells out of the guest's memory, and a virt machine's picture of the screen cell by cell with the display driver's own font, a row in reversed colours included. It requires, at F12, the window's 24 rows to be character for character the last rows of what the serial port has carried since the kernel's first line, laid out by the window's rules, and the status row to name those rows; Page Up to the log's first row and once more, and Page Down to its last and once more, each window compared the same way; `ls` and Enter typed at the window to print nothing on the console; at F10 the shell's console to be exactly what it was; F11 to change nothing and the command typed after it to be that command; and a command given just before F12 to run behind the window without drawing over it, Enter to show the log with that command's output in it, and F12 to show the shell's console with what the command printed meanwhile. On 2026-12-28 it passed on the PC under KVM at 4 CPUs and at 1, under TCG at 4 CPUs (8 runs of 8) and at 1 without an APIC, and on RISC-V and ARM at 1 CPU and at 4: a log of 70 to 77 rows.

A display is read once it has stopped changing: `shows()` waits for two equal reads. The first version of the test took its picture of the shell's console the moment the expected words were on it, and 2 runs in 6 at 4 CPUs under TCG that was a picture of the shell half way through scrolling.

`tests/shell_exit_qemu.py` requires the console task (task 3 on a PC) and the keyboard driver (task 2) both to end without an error after the shell's `exit`. `tests/riscv_boot_qemu.py` compares the display with what the shell printed, as before, and so reads the shell's console through the console task; it and `tests/aarch64_boot_qemu.py` require the input driver and the display driver to end with the shell, which now goes through the console task.

Tried on 11 broken copies of the path, on the PC under KVM, with the unbroken copy passing before and after: all 11 caught (the console not feeding the log, feeding it the carriage return too, or every character twice; the kernel letting a task that is not root read; the position's and the text's addresses exchanged, in the kernel and in the wrapper; the shell beginning at the second character, printing its whole buffer for each piece, stopping after one piece, miscounting, or saying nothing when refused).

Not covered in a guest: a log that has wrapped (the boot's text is a twelfth of it; the host test writes 258 laps), and a reader racing a writer on another CPU (the threaded host test). A read-out at the prompt by a signed-in root does not exist yet.

## Test builds

- To check that no path truncates a capability ID, build with `make EXTRA_CFLAGS=-DEXO_CAP_FIRST_GENERATION=0x10000000000ULL` and run the QEMU suites as usual: every ID in the guest then needs more than 32 bits. `0x7FFFFFFFFFFCULL` starts four generations below the wrap, so IDs also wrap during the run. Combine it with another suite's flag in the same `EXTRA_CFLAGS`. Rebuild without it afterward. `make test-cap-id` covers the table itself on the host.
- To exercise the experimental mailboxes at boot, build with `make EXTRA_CFLAGS=-DEXO_MAILBOX_TEST` and boot the image with one or more CPUs. The serial log reports `[MAILBOX TEST] PASS` or `FAIL`; rebuild without `EXTRA_CFLAGS` to disable the test.
- For a block physical-buffer read test, build with `make EXTRA_CFLAGS=-DEXO_BLOCK_TEST build/os.img`, then run `python3 tests/fs_router_qemu.py --cpus 1 --no-apic --normal-build --block-test --boot-only` (add `--ahci` for AHCI). Add `--large-block-test` to check the 28-bit syscall boundary against a temporary sparse disk. Rebuild without `EXTRA_CFLAGS` afterward.
- To test an in-flight worker crash, build the components with `make EXTRA_CFLAGS=-DEXO_FS_CRASH_TEST build/kernel.bin build/shell_disk.bin build/hello.elf build/spinner.elf build/pong.elf build/ns.elf build/fs_server.elf build/fs_router.elf`, then run `python3 tests/fs_crash_qemu.py --cpus 1 --no-apic` (or `--cpus 4 --kvm`). The suite stops at once with the `make` line to run if `build/` was not built with that flag. Rebuild those components without `EXTRA_CFLAGS` afterward.
- For the two-UID privacy test, build the components with `make EXTRA_CFLAGS=-DEXO_PRIVACY_TEST build/shell_disk.bin build/fs_server.elf build/fs_router.elf build/ns.elf build/hello.elf build/spinner.elf build/pong.elf build/kernel.bin`, then run `python3 tests/ipc_sender_qemu.py --privacy --cpus 1 --no-apic` (or `--cpus 4 --kvm`). The suite stops at once with the `make` line to run if `build/` was not built with that flag. Rebuild those components without `EXTRA_CFLAGS` afterward.
- For routed filesystem integration tests, build with `make EXTRA_CFLAGS='-DEXO_MAILBOX_TEST -DEXO_ROUTER_TEST'`, then run `python3 tests/fs_router_qemu.py --cpus 1 --no-apic --mailbox-test` and `python3 tests/fs_router_qemu.py --cpus 4 --kvm --mailbox-test`. The QEMU tests use snapshot disks. Run `make` afterward to restore the normal image.

## AHCI

After a normal build, `python3 tests/ahci_kernel_probe_qemu.py --cpus 1` verifies absent,
empty, attached and PCI-bridge controllers using temporary snapshot-backed disks.
`python3 tests/boot_select_qemu.py --cpus 1` checks IDE and AHCI selection, mixed disks,
duplicate rejection and unsupported devices. Use `--cpus 4` for SMP or add `--kvm`
where available. `python3 tests/exofs_format_qemu.py --cpus 1 --no-apic --ahci` tests
filesystem persistence, legacy read-only mounting and corruption rejection on temporary images.
`python3 tests/exofs_sharded_qemu.py --cpus 4 --ahci --ahci-irq --ide-scratch` tests sharded persistence.
`python3 tests/fs_router_qemu.py --cpus 4 --normal-build --ahci --ahci-irq --ahci-write-error` injects
one QEMU write error and checks quarantine, retry failure and unchanged temporary disk contents.
For the 28-request worker pipeline test, build with
`make EXTRA_CFLAGS=-DEXO_FS_ASYNC_PIPELINE_TEST build/os.img`, then run
`python3 tests/fs_pool_qemu.py --cpus 4 --ahci --ahci-irq --fs-async-test`.
For an isolated MSI delivery test, build with `make EXTRA_CFLAGS=-DEXO_AHCI_MSI_TEST build/os.img`
and run `python3 tests/ahci_kernel_probe_qemu.py --cpus 4 --msi-test`. It issues one read to a
non-boot AHCI scratch disk and checks the IDT handler; it does not enable async block I/O.
The normal build queues reads with NCQ (`[BLOCK] Backend: ahci-ncq`). To test the single-slot
interrupt path, build with `make EXTRA_CFLAGS=-DEXO_AHCI_NO_NCQ build/os.img` (backend `ahci-irq`)
and add `--ahci-no-ncq` to the `--ahci-irq` commands above. With `--ahci-irq` the runner requires
the backend `ahci-ncq`, and with `--ahci-no-ncq` it requires `ahci-irq`; any other backend fails the run.
Run `make build/os.img` afterward to restore the normal build.

For testing only, `make EXTRA_CFLAGS=-DEXO_ALLOW_UNINSPECTABLE_DISK build/os.img` permits
selection despite detected uninspectable devices and prints a warning; this can select the
wrong disk. `python3 tests/boot_select_qemu.py --cpus 1 --override` tests that build.
Run `make build/os.img` afterward to restore the normal fail-closed kernel.

`python3 tests/ahci_probe_qemu.py --cpus 1` builds an opt-in `EXO_AHCI_PROBE_TEST` image with
the unsafe uninspectable-device override,
tests the Ring-3 probe both without a controller and with QEMU `ich9-ahci` and a temporary,
snapshot-backed scratch disk, then restores the normal build. Use `--cpus 4 --kvm` for SMP.
The Ring-3 probe scans PCI bus 0 and reads a capability-protected, read-only AHCI MMIO page;
it does not itself submit I/O or configure DMA. Kernel discovery and the selected block
backend operate independently of that diagnostic.

## ATA lock benchmark

`python3 tests/fs_bench_qemu.py --kvm` builds the kernel twice (`-DEXO_BENCH`, with and without
`-DEXO_ATA_HOLD_BKL`), runs three repetitions per variant, and restores the normal build.
Use `--runs N` to change the repetition count and `--log PATH` to select a new output file.
By default, results are saved as timestamped JSON Lines files in `benchmark-results/`; an existing
file is never overwritten. The log includes the commit, dirty-worktree flag, build flags,
individual measurements, medians, and any run error.

Each run uses a 2-shard image on four guest CPUs: workers on cores 0/1, a client at queue depths 1
and 28 on core 2, and a `sys_getpid` probe on core 3. Probe throughput is reported per million
guest TSC ticks, not per second; its count and measurement-window ticks are logged separately.
Router job peaks and occupied worker-slot peaks are measured by the router; occupied slots include
requests queued, executing, or awaiting reply collection. Slot means are sampled at each benchmark
submission, not time-weighted. Request-ring depths are sampled after enqueue and can miss entries
already consumed by the worker. These counters add benchmark-only overhead. QEMU/host scheduling
and TSC behavior affect results, so comparisons are not hardware-only measurements.
`SYS_SET_AFFINITY` and router instrumentation exist only in `EXO_BENCH` builds.

Both disk benchmarks guard against a slow host CPU the way the microbenchmark does
(`tests/bench_host.py`; the reasons are under "Syscall and IPC microbenchmark" below). The
runner keeps QEMU on the host's performance cores and records the host CPUs used. The client
takes a reading of the host's speed before and after its phases, `host_cycles`: the median cost
of 16 readings of the cycle counter, with no kernel code in it (`bench_host_cycles()` in
`tests/bench_common.h`), and reports the slower of the two. A run whose reading is more than 5%
above the fastest is printed as left out and is not in the summary (`runs_left_out` counts
them). On 2026-12-22 the reading was 664 cycles on all 20 boots on the performance cores and 820
or 864 on 14 boots forced onto the efficiency cores, where read latency was 2.5 to 3 times
worse. The guard catches a slow core, not every drift: two runs of one build, both reading 664,
differed by 2% to 5%.

Compare dated logs with
`python3 tests/fs_bench_compare.py benchmark-results/older.jsonl benchmark-results/newer.jsonl`.
It compares per-run medians for the `after` variant (use `--variant before` for the BKL baseline),
rejects incomplete or incompatible logs, and warns about dirty worktrees and unrecorded conditions.
New logs include the QEMU version and a benchmark-workload fingerprint; older logs without them
can be compared, but produce a warning. Percentage changes alone do not establish significance.
Logs with `host_cycles` (schema 2) are held to one standard across both files: a run on a slow
host CPU is reported and left out, and the tool stops if either side is left with fewer than
three runs. Schema-1 logs are compared with each other as before, with a warning; a schema-1
log against a schema-2 log is refused. `make test-fs-bench` runs the unit tests of the parsers,
the comparison and the guard (`tests/fs_bench_test.py`, no guest).

## Mixed read/write benchmark

`python3 tests/fs_bench_mixed_qemu.py --kvm` builds once with `-DEXO_BENCH` and runs two clients
in turn on AHCI with NCQ (`--ide` for IDE PIO): the read-only `tests/bench_app.c`, and
`tests/bench_mixed_app.c`, the same client with every 8th request replaced by a 256-byte
overwrite of `bw0.txt` (shard 0) or `bw1.txt` (shard 1). It logs to
`benchmark-results/mixed-<timestamp>.jsonl` and restores the normal build.
For the mixed client `lat_p50`/`lat_p99`/`read_max` cover the reads only and the `write_*`
fields the writes; `cyc_per_op` covers both. A write costs more I/O than a read (data, flush,
inode sectors), so compare read latency between the two clients, not `cyc_per_op`.
`tests/fs_bench_compare.py` does not read these logs; the summary the runner prints is over the
runs at full host speed, as above.

**To compare two kernels on this benchmark use `python3 tests/fs_bench_mixed_against.py <revision>`,
never two runs of the benchmark made one after the other.** It checks the revision out in a
directory of its own, runs the two builds in turn for three rounds or more of four boots each
(about 30 seconds a build a round), and prints for each workload and queue depth the median of
the runs, their range, and whether the two builds' ranges are apart; the logs are kept under
`benchmark-results/mixed-against-<commit>-<time>/`. The figures move more than they look: on one
kernel the median write latency at queue depth 28 ran from 3.4 to 6.6 million cycles between
runs, and the runs of one round lie close together while the level moves from round to round.
On 2026-12-27 one set of four runs of each kernel, taken one after the other, read 3.58 against
4.81 million and was called a regression of a third; twelve runs of each, in turn, read 4.73
against 4.15. The tool refuses fewer than three rounds for that reason. The scheduler work of
that day changed nothing these benchmarks show: with twelve runs a side, before against after,
read p99 at queue depth 28 was 12.19 against 12.03 million cycles and the mixed workload's
15.44 against 15.51, every range overlapping; `tests/fs_bench_qemu.py` read 656 against 648 and
645 million for its p99 at queue depth 28. `--cflags=-D<FLAG>` adds kernel build flags to the benchmark build, to compare a build option; use the `=` form, since the value starts with a dash.

## Syscall and IPC microbenchmark

`python3 tests/ipc_bench_qemu.py --kvm` measures what one operation costs in guest cycles, with
no disk involved. It takes about 7 seconds for one boot at 1 CPU and one at 4, and three boots
of each by default (`--runs N`, `--cpus 1 4`). Unlike the disk benchmarks it builds nothing but
its own program: it measures the binaries in `build/`, so run `make` first. The log
(`benchmark-results/ipc-<timestamp>.jsonl`, or `--log PATH`) records the build flags it found.

`tests/ipc_bench_app.c` is started twice; the first copy serves, the second measures. Each
operation is timed 2,304 times and the first 256 are thrown away:

| Operation | What is timed |
|---|---|
| `empty` | nothing: the cost of the measurement itself (two cycle-counter reads and a call) |
| `getpid` | a bare syscall |
| `wait_any` | a syscall that copies 8 bytes in through the user-access window and returns at once |
| `cap_send_recv` | a capability into the caller's own mailbox and out again (2 syscalls) |
| `doorbell` | ring the server's doorbell, sleep in `sys_mailbox_wait()` until it rings back |
| `sync_ipc` | `sendrec` to the server, which receives and replies |

The first four never leave the calling task. The last two include two task switches; at 4 CPUs
they also include waking a sleeping CPU, so they cost several times more there and vary more.
Read the 1-CPU numbers for the cost of the kernel path and the 4-CPU numbers for the wake-up.
Under TCG the program runs (use it as a smoke test) but the cycle counts mean nothing.

One boot differs from the next by a few percent (`getpid` medians of 575 to 603 cycles over five
boots on 2026-12-22). To compare two builds, alternate them, log each boot, and pass every log:
`python3 tests/ipc_bench_compare.py --base old1.jsonl old2.jsonl --new new1.jsonl new2.jsonl`.
It marks an operation only when the two sides' ranges do not overlap.

Numbers under KVM on 2026-12-22, median cycles over five boots (1 CPU / 4 CPUs): `empty` 46 / 51,
`getpid` 585 / 597, `wait_any` 625 / 624, `cap_send_recv` 1,368 / 1,374, `doorbell` 5,976 / 24,274,
`sync_ipc` 3,961 / 34,901.

The host can make a boot slow, and the tools guard against the two ways found (2026-12-22, i9-12900K). Neither is in the kernel: both show in `empty`, which runs no kernel code.

- **A cold host core.** At 4 CPUs the measuring task often starts on a virtual CPU that had been idle, whose host core was asleep; for the first millisecond or two it runs below speed, and each operation is measured in less than one. `empty` and the operations after it came out 10% to 130% slow, fading in measurement order. `tests/ipc_bench_app.c` keeps its CPU busy for 50 ms (`BENCH_SETTLE_MS`) before the first measurement.
- **An efficiency core.** A virtual CPU that lands on one measures everything 17% to 22% slower for the whole boot (`empty` 54 cycles against 46). `tests/ipc_bench_qemu.py` confines itself, and so QEMU, to the cores Linux lists in `/sys/devices/cpu_core/cpus` when that file exists, and records the host CPUs used in the log.

Before both, 17 of 30 boots at 4 CPUs had a slow `empty` and `getpid` ranged from 565 to 1,245 cycles; after, 1 of 24 and 551 to 593. That one is not explained (something else on the host sharing the core is the candidate, not shown). `tests/ipc_bench_compare.py` uses `empty` as the check: a boot whose `empty` is more than 5% above the fastest seen at that CPU count is reported and left out, and a side left with fewer than three boots is an error, not a result.

Host activity matters even on a core at full speed: with three other performance cores kept busy, the single-task operations rose about 2%. Measure on a quiet machine.

What it cannot show: a difference between two builds of under about 3% in a single-task operation
(5% for `cap_send_recv`). The same source linked at four placements, 16 bytes apart, gave `getpid`
medians of 585 to 599 cycles and `cap_send_recv` of 1,368 to 1,432. To test a suspected regression
of that size, link each build at several placements (`. += K;` after `*(.text.entry)` in a scratch
copy of `adapters/arch/x86_64/linker.ld`) and compare the sets. `-falign-functions` does not move the code: GCC ignores
it under `-Os`. That test moves the whole kernel, in steps of 16 bytes, and so keeps every
function's place within its 16 bytes: it cannot show, or rule out, the effect of an object
added in the middle of the link order, which moves what follows it by its own size. For
that, compare the two kernels' symbol tables: `python3 tools/layout_shift.py <older kernel.elf> <newer kernel.elf>`
prints how far each function moved, one line where the distance changes. On 2026-12-27 a new 317-byte object before the
syscall sources moved them by 333 bytes, 13 off a 16-byte boundary, a synchronous IPC
round trip at 1 CPU measured 2.1% slower than `main` with the ranges apart over 24 boots a
side, the placement test's two sets of medians did not overlap either (3,986 to 4,034
cycles against 4,053 to 4,092), and with the object linked after the machine's objects
every line overlapped again (4,007 against 4,024). The same night the console log added 14 bytes to the console's `put()`, in what was then the third object of the kernel:
the tool showed all the hot code moved by 14, the doorbell round trip at 1 CPU measured 2.8% slower with the ranges apart
(6,130 to 6,290 cycles against 5,973 to 6,128), and with `main`, `stack_chk` and `console` linked behind the machine's objects
every line overlapped (6,013 to 6,213 against 5,953 to 6,160). Run the tool before a comparison is believed: hot code that
moved by anything but a multiple of 64 bytes is a reason to expect a line to come apart.
