#ifndef _EXO_SYSCALL_H_
#define _EXO_SYSCALL_H_

#include <stdbool.h>
#include <stdint.h>
#include "syscall_frame.h"
#include "cap.h"
#include "sched/task_hooks.h"

/* arg0..arg3 and the extra results are numbered as ports/outbound/syscall_frame.h numbers
 * them; which register carries each is the architecture's business. */
enum exo_syscall_num {
    SYS_PRINT      = 0,  /* arg0 = const char *user_str */
    SYS_EXIT       = 1,  /* arg0 = uint64_t exit_code */
    SYS_CAP_MINT   = 2,  /* arg0 = type, arg1 = resource, arg2 = rights -> returns cap_id_t */
    SYS_CAP_BIND   = 3,  /* arg0 = cap_id, arg1 = vaddr, arg2 = map_rights -> returns 0 / -1 */
    SYS_CAP_REVOKE = 4,  /* arg0 = cap_id -> returns 0 / -1 */
    SYS_CAP_GRANT  = 5,  /* arg0 = cap_id, arg1 = new_owner, arg2 = new_rights -> returns 0 / -1 */
    SYS_YIELD      = 6,  /* Voluntarily yield remaining CPU time slice */
    SYS_CAP_UNBIND = 7,  /* arg0 = cap_id -> unmaps page without freeing frame */
    SYS_CAP_SEND   = 8,  /* arg0 = dest_task, arg1 = one of the caller's capabilities, arg2 = rights to
                          * hand it over with (0: it is only named) -> its ID in dest's mailbox */
    SYS_CAP_RECV   = 9,  /* -> returns cap_id_t from caller's mailbox */
    SYS_IRQ_WAIT   = 10, /* arg0 = irq_cap -> pending IRQ count since the last call; never blocks */
    SYS_PORT_IN8   = 11, /* PC only (machine_syscall.h): arg0 = irq_cap, arg1 = port -> 1 byte */
    SYS_CAP_DUP    = 12, /* arg0 = cap_id, arg1 = new_owner, arg2 = new_rights -> returns shared cap */
    SYS_MEM_INFO   = 13, /* -> returns free 4 KiB PMM frame count */
    SYS_DISK_READ   = 14, /* arg0 = disk_cap, arg1 = lba, arg2 = count, arg3 = user_buf */
    /* 15 was SYS_SPAWN_ELF: a program is loaded by its spawner now (SYS_TASK_CREATE). */
    /* 16 was SYS_PORT_OUT8, removed unused; the number is not reused. */
    SYS_PS         = 17, /* arg0 = inspect_cap, arg1 = out_ptr, arg2 = max -> returns count */
    SYS_CAPS       = 18, /* arg0 = inspect_cap, arg1 = out_ptr, arg2 = max -> returns count */
    SYS_GETPID     = 19, /* -> returns caller's exo_task_t */
    SYS_CAP_REPLY  = 20, /* arg0 = reply_cap, arg1 = payload_cap, arg2 = new_rights -> 0 / -1 */
    SYS_KILL       = 21, /* arg0 = inspect_cap, arg1 = target_tid -> 0 / -1 */
    SYS_WRITE      = 22, /* arg0 = fd (1), arg1 = user_buf, arg2 = len (<=512) -> bytes / -1 */
    SYS_DISK_WRITE  = 23, /* arg0 = disk_cap, arg1 = lba, arg2 = count, arg3 = user_buf */
    SYS_CAP_RECV_FROM = 24, /* arg0 = expected cap -> cap; extra 1 = sender task */
    SYS_CAP_RECV_IDENTITY = 25, /* arg0 = expected cap -> cap; extra 1 = task, extras 2 and 3 = UID, GID */
    SYS_SET_IDENTITY = 26, /* root only: arg0 = UID, arg1 = GID -> 0 / -1 */
    /* 27 was SYS_SPAWN_AS; SYS_TASK_CREATE takes an identity. */
    SYS_TASK_ALIVE = 28, /* arg0 = task -> 1 if active, otherwise 0 */
    SYS_IPC_SENDREC = 29, /* arg0 = endpoint, arg1 = message */
    SYS_IPC_RECEIVE = 30, /* arg0 = sender or EXO_IPC_ANY, arg1 = message */
    SYS_IPC_REPLY = 31, /* arg0 = one-shot reply capability, arg1 = message */
    SYS_CAP_NOTIFY = 32, /* arg0 = notification capability */
    SYS_CAP_WAIT_ANY = 33, /* arg0 = cap array, arg1 = count, arg2 = include mailbox */
    SYS_CAP_WAIT_FOR = 34, /* arg0 = expected mailbox cap, arg1 = peer task */
    SYS_DOORBELL_SEND = 35, /* arg0 = mailbox doorbell capability */
    SYS_MAILBOX_TAKE_DOORBELLS = 36, /* -> pending tokens, high bits = peer exits */
    SYS_MAILBOX_WAIT = 37, /* Wait for a mailbox capability or doorbell */
    SYS_CAP_REPLY_VALIDATE = 38, /* arg0 = reply cap, arg1 = expected target */
    SYS_SET_AFFINITY = 39, /* Benchmark builds only: arg0 = CPU, arg1 = exclusive -> current CPU */
    SYS_BLOCK_BIND_CQ = 42, /* arg0 = disk cap, arg1 = CQ page, arg2 = doorbell */
    SYS_BLOCK_SUBMIT = 43, /* arg0 = disk cap, arg1 = struct user_block_req */
    SYS_TICKS = 44, /* -> time since boot in units of 1/EXO_TICK_HZ s, from the kernel clock */
    SYS_IRQ_BIND = 45, /* arg0 = irq_cap, arg1 = own doorbell rung when the line fires -> 0 / -1 */
    SYS_ENTROPY = 46, /* -> 64 random bits from the kernel's entropy pool */
    SYS_IRQ_DONE = 47, /* Machines whose interrupt lines stay raised until served
                          (machine_syscall.h): arg0 = irq_cap -> 0 / -1; the line may fire again */
    SYS_DEVICES = 48, /* arg0 = devices cap, arg1 = struct exo_device out[], arg2 = max -> count / -1 */
    SYS_DEVICE_CAP = 49, /* arg0 = devices cap, arg1 = CAP_MMIO or CAP_IRQ, arg2 = a listed device's
                            registers or line, arg3 = rights -> its capability, the caller's */
    SYS_SPAWN_BUILTIN = 50, /* a task of the built-in user image only: arg0 = entry in that image,
                               arg1 = name, arg2 = name length -> new task or 0 */
    SYS_TIME_SLICE = 52, /* arg0 = time pool cap -> a time slice nobody held, the caller's to keep
                            or pass on (CAP_TIME_SLICE), or EXO_INVALID_CAP */
    SYS_YIELD_TO = 51, /* arg0 = task -> 0 once the caller runs again, having given the rest of its
                          turn to that task; -1 at once if the task cannot run now */
    /* The flight recorder (core/trace/trace.h), in a build with -DEXO_TRACE only: any other
     * kernel answers -1 to both. */
    SYS_TRACE = 53, /* arg0 = tag, arg1 = value: the caller's own stamp among the events -> 0 */
    SYS_TRACE_READ = 54, /* arg0 = inspect cap, arg1 = struct exo_trace_event out[], arg2 = max
                            (1 to EXO_TRACE_READ_MAX) -> events written / -1. The first read
                            stops the recording and begins with a header; a read that returns
                            fewer than max has emptied the ring, and recording goes on */
    SYS_CONSOLE_READ = 55, /* arg0 = inspect cap, arg1 = uint64_t *position, arg2 = char out[],
                              arg3 = max (1 to SYS_IO_MAX_BYTES) -> characters written / -1, for
                              root only. Text of the console log (core/console/console_log.h)
                              from *position on; *position is moved past what was written, and
                              first up to the oldest text still kept or down to the end */
    /* A device's queue, held by the kernel for the task that drives the device
     * (ports/outbound/device_queue.h), on a machine that has such devices; any other
     * answers -1. arg0 is the capability for the queue (CAP_DEVICE_QUEUE, with the right
     * to write) in each. They answer a count or 0, or an EXO_QUEUE_E... value. */
    SYS_QUEUE_BEGIN = 56, /* arg1 = the kind of device expected (its virtio ID), arg2 = which of
                             its queues -> the queue's size. The device is reset first */
    SYS_QUEUE_CONFIG = 57, /* arg1 = offset in the device's own registers, arg2 = 0 to read, 1 to
                              write, arg3 = the byte to write -> the byte read, or 0 */
    SYS_QUEUE_GO = 58, /* the device may use its queue from now on -> 0 */
    SYS_QUEUE_SUBMIT = 59, /* arg1 = const struct exo_queue_request * -> the request's number */
    SYS_QUEUE_TAKE = 60, /* arg1 = struct exo_queue_done * -> 1 and a request the device handed
                            back, or 0 if there is none */
    SYS_QUEUE_END = 61, /* reset the device and give back what the queue held -> 0 */
    SYS_ALLOWANCE = 62, /* arg0 = a task the caller spawned, arg1 = capabilities, arg2 = tasks ->
                           0 / -1. That much of what the caller may still hold, and of the
                           tasks it may still spawn, becomes that task's (sched.h). A task is
                           spawned with room for what the kernel makes for it and no more */
    SYS_TASK_CREATE = 63, /* arg0 = name, arg1 = name length, arg2 = UID, arg3 = GID -> a new
                             task of the caller's, or 0. It has a stack and nothing else, and
                             runs nothing until it is started. EXO_OWN_IDENTITY as the UID is
                             the caller's own UID and GID; any other is root's to give */
    /* The next three are for a task the caller created and has not started, and refuse
     * any other: what a task's image is, its spawner decides before it runs. */
    SYS_TASK_MAP = 64, /* arg0 = task, arg1 = the caller's frame, bound nowhere, arg2 = where in
                          the task, arg3 = rights there -> 0 / -1. The frame is the task's own
                          from then on, and on its count */
    SYS_TASK_START = 65, /* arg0 = task, arg1 = entry -> 0 / -1 */
    SYS_TASK_DROP = 66, /* arg0 = task -> 0 / -1: it is ended, never having run */
#ifdef EXO_AHCI_PROBE_TEST
    SYS_PCI_CONFIG_READ = 40, /* arg0 = PCI cap, arg1 = BDF, arg2 = aligned offset */
    SYS_AHCI_PROBE_MMIO = 41, /* arg0 = PCI cap, arg1 = BDF -> read-only MMIO cap */
#endif
};

#define EXO_OWN_IDENTITY UINT64_MAX /* SYS_TASK_CREATE */

#define EXO_DISK_EIO (-5)
#define EXO_TICK_HZ 100U /* Timer interrupt rate, and the unit of SYS_TICKS. */
_Static_assert(1000000U % EXO_TICK_HZ == 0, "a tick must be a whole number of microseconds");

/* The functions the scheduler calls back are declared in sched/task_hooks.h. */
exo_task_t exo_syscall_current_task(void);
/* Put capability `id` in dest's mailbox, stamped with the caller's identity; with
 * new_rights, grant it to dest as well. False if dest is gone, its mailbox is full, or
 * the caller may not pass the capability. Caller 0 is the kernel at boot: its
 * capability is not checked, so check each mint before sending it. */
bool exo_mailbox_send(exo_task_t caller, exo_task_t dest, cap_id_t id, uint16_t new_rights);
bool exo_notification_ring_kernel(cap_id_t doorbell);
bool exo_syscall_io_init(void);
/* A task made a syscall and `tf` is its saved frame; the caller holds the kernel lock.
 * Everything a syscall does to the caller happens here: it may exit, give up the CPU,
 * block, or get a result. Returns the frame to resume, as the scheduler gives it: this
 * task's, another task's, or 0 when the CPU has nothing to run. The architecture's trap
 * handler calls this and nothing else for a syscall; trap_policy.h has the other traps. */
uint64_t exo_syscall_enter(struct trapframe *tf);
void exo_irq_notify(uint32_t irq_line);

#endif /* !_EXO_SYSCALL_H_ */
