#ifndef _LIBOS_EXO_USER_H_
#define _LIBOS_EXO_USER_H_

#include <stdint.h>
#include <stddef.h>
#include "inbound/syscall.h"
#include "inbound/sync_ipc.h"
#include "sched/sched.h"
#include "block_cq.h"
#include "devices.h"
#include "device_queue.h"
#include "trace/trace.h"
/* The architecture's syscall instruction and cycle counter: exo_syscall0() to
 * exo_syscall4(), exo_syscall1_extra(), exo_arch_cycles(). */
#include "user_syscall.h"
#include "exo_config.h"

static inline __attribute__((noreturn)) void sys_exit(uint64_t code) {
    exo_syscall1(SYS_EXIT, code);
    for (;;) {}
}

/* Built-in drivers are linked into the kernel image, where only their code and
 * read-only data are user-mapped (the kernel's linker script), so they get no canary state. */
#ifndef EXO_BUILTIN_DRIVER
__attribute__((weak))
uintptr_t __stack_chk_guard = (uintptr_t)0x4A7C159E3779B900ULL;

/* 64 random bits from the kernel's entropy pool, unrelated to any other task's. */
static inline uint64_t sys_entropy(void) {
    return exo_syscall0(SYS_ENTROPY);
}

/* The canary comes from the kernel, which did not boot without real randomness: a
 * program needs no random-number instruction of its own, on any architecture. Its low
 * byte is zero, so that a string copy cannot carry it along. */
__attribute__((no_stack_protector))
static inline void exo_user_init_canary(void) {
    uint64_t random = sys_entropy();
    /* A kernel that does not know the call answers -1. Better no program than one whose
     * canary anybody can name. */
    if (random == (uint64_t)-1) sys_exit(0xE170ULL);
    __stack_chk_guard = (uintptr_t)(random & ~0xFFULL);
}


__attribute__((weak, noreturn, no_stack_protector))
void __stack_chk_fail(void) {
    sys_exit(0xDEADULL);
}
#endif /* !EXO_BUILTIN_DRIVER */

static inline int64_t sys_print(const char *str) {
    return (int64_t)exo_syscall1(SYS_PRINT, (uint64_t)(uintptr_t)str);
}

#ifdef EXO_AHCI_PROBE_TEST
static inline int64_t sys_pci_config_read(cap_id_t cap, uint16_t bdf, uint32_t offset) {
    return (int64_t)exo_syscall3(SYS_PCI_CONFIG_READ, cap, bdf, offset);
}

static inline cap_id_t sys_ahci_probe_mmio(cap_id_t cap, uint16_t bdf) {
    return (cap_id_t)exo_syscall2(SYS_AHCI_PROBE_MMIO, cap, bdf);
}
#endif

/* A new capability of `type` for the caller; its resource is chosen by the kernel. */
static inline cap_id_t sys_cap_mint(enum cap_type type, uint16_t rights) {
    return (cap_id_t)exo_syscall3(SYS_CAP_MINT, type, 0, rights);
}

static inline cap_id_t sys_cap_mint_frame(uint16_t rights) {
    return sys_cap_mint(CAP_FRAME, rights);
}

static inline cap_id_t sys_ipc_create_endpoint(void) {
    return sys_cap_mint(CAP_ENDPOINT, CAP_RIGHT_WRITE | CAP_RIGHT_GRANT);
}

static inline cap_id_t sys_cap_mint_notification(void) {
    return sys_cap_mint(CAP_NOTIFICATION, CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT);
}

static inline int64_t sys_cap_notify(cap_id_t cap) {
    return (int64_t)exo_syscall1(SYS_CAP_NOTIFY, cap);
}

static inline int64_t sys_cap_wait_any(const cap_id_t *caps, size_t count, bool mailbox) {
    return (int64_t)exo_syscall3(SYS_CAP_WAIT_ANY, (uint64_t)(uintptr_t)caps, count, mailbox);
}

static inline int64_t sys_cap_wait_for(cap_id_t expected, exo_task_t peer) {
    return (int64_t)exo_syscall2(SYS_CAP_WAIT_FOR, expected, peer);
}

static inline cap_id_t sys_mailbox_create_doorbell(void) {
    return sys_cap_mint(CAP_DOORBELL, CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT);
}

static inline int64_t sys_mailbox_ring(cap_id_t cap) {
    return (int64_t)exo_syscall1(SYS_DOORBELL_SEND, cap);
}

static inline uint64_t sys_mailbox_take_doorbells(void) {
    return exo_syscall0(SYS_MAILBOX_TAKE_DOORBELLS);
}

static inline int64_t sys_mailbox_wait(bool include_caps) {
    return (int64_t)exo_syscall1(SYS_MAILBOX_WAIT, include_caps);
}

static inline int64_t sys_block_bind_cq(cap_id_t disk, void *cq, cap_id_t doorbell) {
    return (int64_t)exo_syscall3(SYS_BLOCK_BIND_CQ, disk, (uint64_t)(uintptr_t)cq, doorbell);
}

static inline int64_t sys_block_submit(cap_id_t disk, const struct user_block_req *request) {
    return (int64_t)exo_syscall2(SYS_BLOCK_SUBMIT, disk, (uint64_t)(uintptr_t)request);
}

static inline int64_t sys_cap_reply_validate(cap_id_t cap, exo_task_t target) {
    return (int64_t)exo_syscall2(SYS_CAP_REPLY_VALIDATE, cap, target);
}

static inline int64_t sys_ipc_sendrec(cap_id_t endpoint, struct exo_ipc_message *message) {
    return (int64_t)exo_syscall2(SYS_IPC_SENDREC, endpoint, (uint64_t)(uintptr_t)message);
}

static inline int64_t sys_ipc_receive(exo_task_t from, struct exo_ipc_message *message) {
    return (int64_t)exo_syscall2(SYS_IPC_RECEIVE, from, (uint64_t)(uintptr_t)message);
}

static inline int64_t sys_ipc_reply(cap_id_t reply, const struct exo_ipc_message *message) {
    return (int64_t)exo_syscall2(SYS_IPC_REPLY, reply, (uint64_t)(uintptr_t)message);
}

static inline int64_t sys_cap_bind(cap_id_t cap, uint64_t vaddr, uint16_t rights) {
    return (int64_t)exo_syscall3(SYS_CAP_BIND, cap, vaddr, rights);
}

static inline int64_t sys_cap_unbind(cap_id_t cap) {
    return (int64_t)exo_syscall1(SYS_CAP_UNBIND, cap);
}

static inline int64_t sys_cap_grant(cap_id_t cap, exo_task_t new_owner, uint16_t new_rights) {
    return (int64_t)exo_syscall3(SYS_CAP_GRANT, cap, new_owner, new_rights);
}

static inline cap_id_t sys_cap_dup(cap_id_t cap, exo_task_t new_owner, uint16_t new_rights) {
    return (cap_id_t)exo_syscall3(SYS_CAP_DUP, cap, new_owner, new_rights);
}

static inline int64_t sys_cap_revoke(cap_id_t cap) {
    return (int64_t)exo_syscall1(SYS_CAP_REVOKE, cap);
}

/* Put `cap` in dest's mailbox and, with new_rights, grant it to dest as well. */
static inline int64_t sys_cap_transfer(exo_task_t dest, cap_id_t cap, uint16_t new_rights) {
    return (int64_t)exo_syscall3(SYS_CAP_SEND, dest, cap, new_rights);
}

static inline int64_t sys_cap_send(exo_task_t dest, cap_id_t cap) {
    return sys_cap_transfer(dest, cap, 0);
}

static inline cap_id_t sys_cap_recv_id(cap_id_t expected) {
    return (cap_id_t)exo_syscall1(SYS_CAP_RECV, expected);
}

static inline cap_id_t sys_cap_recv(void) {
    return sys_cap_recv_id(EXO_INVALID_CAP);
}

struct exo_ipc_identity {
    exo_task_t sender;
    uint64_t uid;
    uint64_t gid;
};

/* The kernel returns the sender, its UID and its GID as the three extra results. */
static inline cap_id_t sys_cap_recv_identity(cap_id_t expected, struct exo_ipc_identity *identity) {
    uint64_t extra[3];
    cap_id_t cap = (cap_id_t)exo_syscall1_extra(SYS_CAP_RECV_IDENTITY, expected, extra);
    if (identity) {
        identity->sender = (exo_task_t)extra[0];
        identity->uid = extra[1];
        identity->gid = extra[2];
    }
    return cap;
}

/* The kernel returns the sender as the first extra result and leaves the other two. */
static inline cap_id_t sys_cap_recv_from(cap_id_t expected, exo_task_t *sender) {
    uint64_t extra[3];
    cap_id_t cap = (cap_id_t)exo_syscall1_extra(SYS_CAP_RECV_FROM, expected, extra);
    if (sender) *sender = (exo_task_t)extra[0];
    return cap;
}

static inline int64_t sys_set_identity(uint64_t uid, uint64_t gid) {
    return (int64_t)exo_syscall2(SYS_SET_IDENTITY, uid, gid);
}

/* Have `doorbell`, one of the caller's own, rung each time the IRQ line fires. A driver
 * then sleeps in sys_mailbox_wait() and reads the count with sys_irq_wait() when woken. */
static inline int64_t sys_irq_bind(cap_id_t irq_cap, cap_id_t doorbell) {
    return (int64_t)exo_syscall2(SYS_IRQ_BIND, irq_cap, doorbell);
}

/* The number of times the line fired since the last call. It returns at once, 0 included. */
static inline int64_t sys_irq_wait(cap_id_t irq_cap) {
    return (int64_t)exo_syscall1(SYS_IRQ_WAIT, irq_cap);
}

/* On a machine whose interrupt lines stay raised until the device is served, a line that
 * has fired is held back until its driver calls this, having served the device. On a PC
 * there is no such call (-1). */
static inline int64_t sys_irq_done(cap_id_t irq_cap) {
    return (int64_t)exo_syscall1(SYS_IRQ_DONE, irq_cap);
}

static inline int64_t sys_port_in8(cap_id_t irq_cap, uint16_t port) {
    return (int64_t)exo_syscall2(SYS_PORT_IN8, irq_cap, port);
}

static inline uint64_t sys_mem_info(void) {
    return exo_syscall0(SYS_MEM_INFO);
}

static inline int64_t sys_disk_read(cap_id_t disk_cap, uint32_t lba, uint8_t count, void *buf) {
    return (int64_t)exo_syscall4(SYS_DISK_READ, disk_cap, lba, count, (uint64_t)(uintptr_t)buf);
}

static inline int64_t sys_disk_write(cap_id_t disk_cap, uint32_t lba, uint8_t count, const void *buf) {
    return (int64_t)exo_syscall4(SYS_DISK_WRITE, disk_cap, lba, count, (uint64_t)(uintptr_t)buf);
}

static inline exo_task_t sys_getpid(void) {
    return (exo_task_t)exo_syscall0(SYS_GETPID);
}

/* Benchmark builds only; returns the CPU the caller currently runs on, or -1. */
static inline int64_t sys_set_affinity(uint32_t cpu, bool exclusive) {
    return (int64_t)exo_syscall2(SYS_SET_AFFINITY, cpu, exclusive);
}

static inline int64_t sys_task_alive(exo_task_t tid) {
    return (int64_t)exo_syscall1(SYS_TASK_ALIVE, tid);
}

/* A new, empty task of the caller's and what makes a program of it; exo_spawn()
 * (exo_spawn.h) does all of it from an ELF image. `name` is what the task is called in a
 * task listing (its first 15 characters); 0 for the kernel's default. */
static inline exo_task_t sys_task_create(const char *name, uint64_t uid, uint64_t gid) {
    size_t name_len = 0;
    while (name && name[name_len]) name_len++;
    return (exo_task_t)exo_syscall4(SYS_TASK_CREATE, (uint64_t)(uintptr_t)name, name_len, uid, gid);
}

static inline int64_t sys_task_map(exo_task_t task, cap_id_t frame, uint64_t vaddr, uint16_t rights) {
    return (int64_t)exo_syscall4(SYS_TASK_MAP, task, frame, vaddr, rights);
}

static inline int64_t sys_task_start(exo_task_t task, uint64_t entry) {
    return (int64_t)exo_syscall2(SYS_TASK_START, task, entry);
}

static inline int64_t sys_task_drop(exo_task_t task) {
    return (int64_t)exo_syscall1(SYS_TASK_DROP, task);
}

static inline int64_t sys_ps(cap_id_t inspect_cap, struct exo_task_info *out, size_t max_entries) {
    return (int64_t)exo_syscall3(SYS_PS, inspect_cap, (uint64_t)(uintptr_t)out, max_entries);
}

/* Give a task the caller spawned part of what the caller may still hold in the capability
 * table and of the tasks it may still spawn (core/sched/sched.h). A task is spawned with
 * room for what the kernel made for it and nothing more: it can be handed nothing, a time
 * slice included, until its spawner has given it room. 0, or -1 with nothing given. */
static inline int64_t sys_allowance_give(exo_task_t child, uint32_t caps, uint32_t tasks) {
    return (int64_t)exo_syscall3(SYS_ALLOWANCE, child, caps, tasks);
}

/* What the caller itself may still hold and spawn. False if the kernel will not say. */
static inline bool exo_own_allowance(uint32_t *caps, uint32_t *tasks) {
    struct exo_task_info self;
    if (sys_ps(EXO_INVALID_CAP, &self, 1) != 1) return false;
    *caps = self.cap_room;
    *tasks = self.task_room;
    return true;
}

/* `pages` more of stack, below the one page a task is started with; called once, first
 * thing, by a program that needs them. They are frames of the program's own, out of its
 * room. What lies below stays unmapped, so a stack that runs over is still a fault.
 * False if there is no room for all of them: use no more than one page then. */
static inline bool exo_stack_grow(uint32_t pages) {
    if (pages > USER_STACK_MAX_PAGES - 1) return false;
    for (uint32_t i = 1; i <= pages; i++) {
        cap_id_t frame = sys_cap_mint_frame(CAP_RIGHT_READ | CAP_RIGHT_WRITE);
        if (frame == EXO_INVALID_CAP ||
            sys_cap_bind(frame, USER_STACK_VADDR - (uint64_t)i * ARCH_PAGE_SIZE,
                         CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) return false;
    }
    return true;
}

/* The flight recorder, in a kernel built with -DEXO_TRACE; any other answers -1 to both.
 * A stamp of the caller's own among the kernel's events: a tag and a value. */
static inline int64_t sys_trace(uint64_t tag, uint64_t value) {
    return (int64_t)exo_syscall2(SYS_TRACE, tag, value);
}

/* Take events out of the recorder, oldest first, for the holder of the right to inspect
 * tasks: how many were written, or -1. The first read stops the recording and begins
 * with a header; read again while a read returns `max_events`, and no more: a read that
 * returns fewer has emptied the ring, and the recording has gone on. */
static inline int64_t sys_trace_read(cap_id_t inspect_cap, struct exo_trace_event *out, size_t max_events) {
    return (int64_t)exo_syscall3(SYS_TRACE_READ, inspect_cap, (uint64_t)(uintptr_t)out, max_events);
}

/* Text out of the kernel's console log, which keeps the last 16 KiB the console was
 * given: up to `max` characters (at most SYS_IO_MAX_BYTES) from *position on, for a task
 * that is root and holds the right to inspect tasks; how many were written, or -1. Every
 * character has a position, counted from the first one of the boot. *position is moved
 * past what was written; before that it is moved up to the oldest character still kept,
 * if the log no longer holds the one asked for, and down to the end if it was beyond it,
 * so what a reader missed is (*position after) - (the count) - (*position before), and a
 * read from UINT64_MAX writes nothing and says where the end is. */
static inline int64_t sys_console_read(cap_id_t inspect_cap, uint64_t *position, char *out, size_t max) {
    return (int64_t)exo_syscall4(SYS_CONSOLE_READ, inspect_cap, (uint64_t)(uintptr_t)position,
                                 (uint64_t)(uintptr_t)out, max);
}

static inline int64_t sys_caps(cap_id_t inspect_cap, struct exo_cap_info *out, size_t max_entries) {
    return (int64_t)exo_syscall3(SYS_CAPS, inspect_cap, (uint64_t)(uintptr_t)out, max_entries);
}

/* What the kernel records of one of the caller's own capabilities, found in the list of
 * them that SYS_CAPS gives any task. `scratch` holds that list, and the answer points
 * into it. Null means `cap` is not among the first `entries` capabilities the task holds:
 * an error for the caller to report, never an answer. */
static inline const struct exo_cap_info *exo_own_cap(cap_id_t cap, struct exo_cap_info *scratch,
                                                     size_t entries) {
    int64_t held = sys_caps(EXO_INVALID_CAP, scratch, entries);
    for (int64_t i = 0; i < held; i++) {
        if (scratch[i].id == cap) return &scratch[i];
    }
    return 0;
}

/* Where a device's registers are once the page they are in is bound at `page_vaddr`.
 * `registers` is their physical address, as the device list and the capability for them
 * give it: a device's registers need not start a page. */
static inline volatile uint32_t *exo_registers_at(uint64_t page_vaddr, uint64_t registers) {
    return (volatile uint32_t *)(uintptr_t)(page_vaddr + registers % ARCH_PAGE_SIZE);
}

/* The type of one of the caller's own capabilities; CAP_NONE as exo_own_cap() gives
 * null. A task uses this to tell what it has been sent without relying on the order
 * things arrive in. */
static inline enum cap_type exo_own_cap_type(cap_id_t cap, struct exo_cap_info *scratch,
                                             size_t entries) {
    const struct exo_cap_info *info = exo_own_cap(cap, scratch, entries);
    return info ? (enum cap_type)info->type : CAP_NONE;
}

/* One of the caller's own capabilities of `type`: the first that SYS_CAPS lists among
 * `entries`, EXO_INVALID_CAP if there is none. For what a task is given without a
 * message in its mailbox, as time is. */
static inline cap_id_t exo_own_cap_of_type(enum cap_type type, struct exo_cap_info *scratch,
                                           size_t entries) {
    int64_t held = sys_caps(EXO_INVALID_CAP, scratch, entries);
    for (int64_t i = 0; i < held; i++) {
        if (scratch[i].type == type) return scratch[i].id;
    }
    return EXO_INVALID_CAP;
}

/* For the holder of the time slices nobody holds (CAP_TIME_POOL): one of them, the
 * caller's own (CAP_TIME_SLICE), to keep or to pass on with sys_cap_grant(). A task has a
 * turn in the scheduler's round for every slice it holds, and none without one. */
static inline cap_id_t sys_time_slice(cap_id_t pool) {
    return (cap_id_t)exo_syscall1(SYS_TIME_SLICE, pool);
}

/* Give `task` a capability of its own for what `cap` names, with `rights`, in its mailbox.
 * The copy is first the caller's and then handed over: the kernel delivers only what the
 * sender owns, so a copy made the receiver's at once (sys_cap_dup() for another task)
 * could not be announced to it. The copy's ID, which is the receiver's from then on, or
 * EXO_INVALID_CAP if no copy could be made or the mailbox is full. */
static inline cap_id_t exo_cap_share(exo_task_t task, cap_id_t cap, uint16_t rights) {
    cap_id_t copy = sys_cap_dup(cap, sys_getpid(), rights | CAP_RIGHT_GRANT);
    if (copy == EXO_INVALID_CAP) return EXO_INVALID_CAP;
    if (sys_cap_transfer(task, copy, rights) == 0) return copy;
    sys_cap_revoke(copy);
    return EXO_INVALID_CAP;
}

/* Give `task` a time slice from the pool. A task that has just been started does not run
 * until it holds one, or is lent a turn with sys_yield_to(). False if no slice is free
 * or the task is gone. The slice is free again when the task exits. */
static inline bool exo_give_time(cap_id_t pool, exo_task_t task) {
    cap_id_t slice = sys_time_slice(pool);
    if (slice == EXO_INVALID_CAP) return false;
    if (sys_cap_grant(slice, task, CAP_RIGHT_READ | CAP_RIGHT_GRANT) == 0) return true;
    sys_cap_revoke(slice);
    return false;
}

/* For the holder of the machine's devices (CAP_DEVICES), the first task: the list of
 * them, and a capability of the caller's own for a listed device's page of registers
 * (CAP_MMIO, resource its address) or interrupt line (CAP_IRQ, resource the line). */
static inline int64_t sys_devices(cap_id_t devices, struct exo_device *out, size_t max_entries) {
    return (int64_t)exo_syscall3(SYS_DEVICES, devices, (uint64_t)(uintptr_t)out, max_entries);
}

static inline cap_id_t sys_device_cap(cap_id_t devices, enum cap_type type, uint64_t resource,
                                      uint16_t rights) {
    return (cap_id_t)exo_syscall4(SYS_DEVICE_CAP, devices, type, resource, rights);
}

/* A device whose queue the kernel keeps (device_queue.h), for the task that holds the
 * capability for it: each call answers a count or 0, or an EXO_QUEUE_E... value. Begin
 * resets the device, which must be of `kind` (its virtio ID), and sets up its queue
 * number `queue_index`; the answer is the queue's size. */
static inline int64_t sys_queue_begin(cap_id_t queue, uint32_t kind, uint32_t queue_index) {
    return (int64_t)exo_syscall3(SYS_QUEUE_BEGIN, queue, kind, queue_index);
}

/* A byte of the device's own registers, `offset` bytes into them. */
static inline int64_t sys_queue_config_read(cap_id_t queue, uint32_t offset) {
    return (int64_t)exo_syscall4(SYS_QUEUE_CONFIG, queue, offset, 0, 0);
}

static inline int64_t sys_queue_config_write(cap_id_t queue, uint32_t offset, uint8_t value) {
    return (int64_t)exo_syscall4(SYS_QUEUE_CONFIG, queue, offset, 1, value);
}

/* The device may use its queue from now on. */
static inline int64_t sys_queue_go(cap_id_t queue) {
    return (int64_t)exo_syscall1(SYS_QUEUE_GO, queue);
}

/* Put a request in: its number, which sys_queue_take() gives back when the device has
 * handed the request back. */
static inline int64_t sys_queue_submit(cap_id_t queue, const struct exo_queue_request *request) {
    return (int64_t)exo_syscall2(SYS_QUEUE_SUBMIT, queue, (uint64_t)(uintptr_t)request);
}

/* 1 and the oldest request the device has handed back, or 0 if there is none. */
static inline int64_t sys_queue_take(cap_id_t queue, struct exo_queue_done *done) {
    return (int64_t)exo_syscall2(SYS_QUEUE_TAKE, queue, (uint64_t)(uintptr_t)done);
}

/* Reset the device and give back everything its queue held. */
static inline int64_t sys_queue_end(cap_id_t queue) {
    return (int64_t)exo_syscall1(SYS_QUEUE_END, queue);
}

/* For a task of the kernel's built-in user image: start another one at `entry`, a
 * function of that image. 0 if it cannot be started. */
static inline exo_task_t sys_spawn_builtin(void (*entry)(void), const char *name) {
    size_t length = 0;
    while (name[length]) length++;
    return (exo_task_t)exo_syscall3(SYS_SPAWN_BUILTIN, (uint64_t)(uintptr_t)entry,
                                    (uint64_t)(uintptr_t)name, length);
}

static inline void sys_yield(void) {
    exo_syscall0(SYS_YIELD);
}

/* Give the rest of this turn to `task`, which runs in the caller's place until the next
 * tick at the latest; the task needs no time slice of its own. 0 once the caller runs
 * again; -1 at once, with nothing given, if the task cannot run now (it is asleep, gone,
 * or on another CPU). */
static inline int64_t sys_yield_to(exo_task_t task) {
    return (int64_t)exo_syscall1(SYS_YIELD_TO, task);
}

/* Time since boot in ticks of 1/EXO_TICK_HZ second, read from the kernel clock. */
static inline uint64_t sys_ticks(void) {
    return exo_syscall0(SYS_TICKS);
}

/* The tick count at which a wait of at least `ms` milliseconds, started now, is over.
 * Bound waits on another task with this, never with a count of sys_yield() spins:
 * how long a spin takes depends on the host. */
static inline uint64_t exo_deadline_ms(uint32_t ms) {
    return sys_ticks() + ((uint64_t)ms * EXO_TICK_HZ + 999U) / 1000U + 1U;
}

static inline bool exo_deadline_passed(uint64_t deadline) {
    return sys_ticks() >= deadline;
}

/* Benchmark builds only: move to `cpu` and report whether that happened. */
static inline bool exo_bench_pin(uint32_t cpu, bool exclusive) {
    for (int tries = 0; tries < 2000; tries++) {
        if (sys_set_affinity(cpu, exclusive) == (int64_t)cpu) return true;
        sys_yield();
    }
    return false;
}

static inline cap_id_t sys_cap_mint_reply(void) {
    return sys_cap_mint(CAP_REPLY, CAP_RIGHT_WRITE | CAP_RIGHT_GRANT);
}

static inline int64_t sys_cap_reply(cap_id_t reply_cap, cap_id_t payload_cap, uint16_t new_rights) {
    return (int64_t)exo_syscall3(SYS_CAP_REPLY, reply_cap, payload_cap, new_rights);
}

static inline int64_t sys_kill(cap_id_t inspect_cap, exo_task_t target_tid) {
    return (int64_t)exo_syscall2(SYS_KILL, inspect_cap, target_tid);
}

static inline int64_t sys_write(uint64_t fd, const void *buf, size_t len) {
    return (int64_t)exo_syscall3(SYS_WRITE, fd, (uint64_t)(uintptr_t)buf, len);
}

#endif /* !_LIBOS_EXO_USER_H_ */
