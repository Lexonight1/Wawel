#include "trace/trace.h"
#include "syscall_internal.h"
#include "console.h"
#include "console/console_log.h"
#include "devices.h"
#include "sched/sched.h"
#include "mm/pmm.h"
#include "smp.h"
#include "smp/kernel_lock.h"
#include "clock.h"
#include "entropy.h"
#include "block.h"
#include "exo_config.h"


static volatile uint64_t irq_pending[EXO_IRQ_LINES];
static exo_spinlock_t disk_buffer_lock = EXO_SPINLOCK_INIT;
static uint64_t disk_buffer_phys;

struct io_wait {
    struct block_irq_req req;
    struct exo_dma_segment pins[BLOCK_IRQ_MAX_SEGMENTS];
    size_t pin_count;
    uint32_t staged_count;
    exo_task_t owner;
    uint64_t generation;
    uint64_t user_buf;
    size_t bytes;
    bool copyout;
};

static struct io_wait io_waiters[MAX_TASKS];

_Static_assert(BLOCK_IRQ_MAX_SEGMENTS >=
               (DISK_MAX_SECTORS_PER_IO * SECTOR_SIZE + PAGE_SIZE - 2) / PAGE_SIZE + 1,
               "block I/O segment capacity");

static bool io_release_pins(struct io_wait *io) {
    if (!exo_cap_unpin_dma_range(io->pins, &io->pin_count)) {
        kprint("[BLOCK] DMA pin release failed; task retained.\n");
        return false;
    }
    return true;
}

static void io_free_staging(struct io_wait *io) {
    for (uint32_t i = 0; i < io->staged_count; i++)
        pmm_free_frame(io->req.segments[i].phys_addr);
    io->staged_count = 0;
}

static bool io_data_done(void *opaque) {
    struct io_wait *io = opaque;
    if (!io_release_pins(io)) return false;
    io_free_staging(io);
    return true;
}

static void io_irq_complete(void *opaque, int status) {
    struct io_wait *io = opaque;
    if (!io_release_pins(io)) return;
    bool copyout = status == BLOCK_OK && !io->req.is_write &&
                   io->staged_count && sched_get_task(io->owner);
    if (copyout) io->copyout = true;
    else io_free_staging(io);
    exo_task_t owner = io->owner;
    uint64_t generation = io->generation;
    if (!sched_complete_block_io(owner, generation,
                                 status == BLOCK_OK ? 0 : EXO_DISK_EIO)) {
        kprint("[BLOCK] Could not complete blocked I/O task.\n");
        return;
    }
    if (!copyout) *io = (struct io_wait){0};
}

void exo_syscall_io_finished(struct trapframe *tf, int status) {
    arch_syscall_return(tf, (uint64_t)(int64_t)status);
}

void exo_syscall_io_resume(struct task *task, struct trapframe *tf) {
    int slot = sched_get_task_slot(task->id);
    if (slot < 0) return;
    struct io_wait *io = &io_waiters[slot];
    if (io->owner != task->id || !io->copyout) return;
    if (!exo_validate_user_buffer(task->space, io->user_buf, io->bytes, true)) {
        arch_syscall_return(tf, (uint64_t)-1);
    } else {
        uint64_t user = io->user_buf;
        for (uint32_t i = 0; i < io->staged_count; i++) {
            const struct block_irq_segment *segment = &io->req.segments[i];
            exo_copy_to_user(user, arch_phys_ptr(segment->phys_addr), segment->length);
            user += segment->length;
        }
    }
    io_free_staging(io);
    *io = (struct io_wait){0};
}

void exo_syscall_io_cleanup(exo_task_t task) {
    for (int i = 0; i < MAX_TASKS; i++) {
        struct io_wait *io = &io_waiters[i];
        if (io->owner != task) continue;
        if (!io_release_pins(io)) return;
        io_free_staging(io);
        *io = (struct io_wait){0};
    }
}

static int disk_transfer_irq(exo_task_t caller, uint64_t space, bool write,
                            uint64_t lba, uint32_t count, uint64_t user_buf) {
    int slot = sched_get_task_slot(caller);
    if (slot < 0 || io_waiters[slot].owner) return -1;
    struct io_wait *io = &io_waiters[slot];
    *io = (struct io_wait){0};
    io->owner = caller;
    io->user_buf = user_buf;
    io->bytes = count * SECTOR_SIZE;
    io->req.lba = lba;
    io->req.sector_count = count;
    io->req.is_write = write;
    io->req.context = io;
    io->req.data_done = io_data_done;
    io->req.complete = io_irq_complete;

    enum exo_dma_pin_result pin_status =
        exo_cap_pin_dma_range(caller, space, user_buf, io->bytes, !write,
                              io->pins, BLOCK_IRQ_MAX_SEGMENTS, &io->pin_count);
    if (pin_status == EXO_DMA_PIN_CLEANUP_FAILED) {
        kprint("[BLOCK] DMA pin rollback failed.\n");
        return -1;
    }
    if (pin_status == EXO_DMA_PIN_OK) {
        io->req.segment_count = (uint32_t)io->pin_count;
        for (size_t i = 0; i < io->pin_count; i++) {
            io->req.segments[i] = (struct block_irq_segment){
                io->pins[i].phys_addr, (uint32_t)io->pins[i].length,
            };
        }
    } else {
        size_t remaining = io->bytes;
        uint64_t user = user_buf;
        while (remaining) {
            uint64_t phys = pmm_alloc_frame();
            if (!phys) {
                io_free_staging(io);
                *io = (struct io_wait){0};
                return -1;
            }
            uint32_t bytes = remaining > PAGE_SIZE ? PAGE_SIZE : (uint32_t)remaining;
            io->req.segments[io->staged_count++] = (struct block_irq_segment){phys, bytes};
            if (write) exo_copy_from_user(arch_phys_ptr(phys), user, bytes);
            user += bytes;
            remaining -= bytes;
        }
        io->req.segment_count = io->staged_count;
    }

    io->generation = sched_begin_block_io(caller);
    if (!io->generation) {
        if (!io_release_pins(io)) return -1;
        io_free_staging(io);
        *io = (struct io_wait){0};
        return -1;
    }
    int status = block_submit_irq(&io->req);
    if (status != BLOCK_OK) {
        if (!sched_cancel_block_io(caller, io->generation)) {
            kprint("[BLOCK] Could not cancel blocked I/O task.\n");
            return EXO_DISK_EIO;
        }
        if (!io_release_pins(io)) return -1;
        io_free_staging(io);
        *io = (struct io_wait){0};
        return status == BLOCK_ERR_IO ? EXO_DISK_EIO : -1;
    }
    return 0;
}
bool exo_syscall_io_init(void) {
    disk_buffer_phys = pmm_alloc_contiguous(
        (DISK_MAX_SECTORS_PER_IO * SECTOR_SIZE + PAGE_SIZE - 1) / PAGE_SIZE);
    return disk_buffer_phys != 0;
}

/* Kernel-owned doorbell per line, rung when the line fires so that its driver can sleep
 * in SYS_MAILBOX_WAIT instead of polling SYS_IRQ_WAIT. */
static cap_id_t irq_bells[EXO_IRQ_LINES];

void exo_irq_notify(uint32_t irq_line) {
    exo_trace(EXO_TRACE_IRQ, 0, irq_line, 0);
    if (irq_line >= EXO_IRQ_LINES) {
        /* No driver can have bound it, so nobody will serve the device. */
        kprint("[IRQ] An interrupt on a line beyond the kernel's books was dropped.\n");
        return;
    }
    irq_pending[irq_line]++;
    cap_id_t bell = irq_bells[irq_line];
    if (bell != EXO_INVALID_CAP && !exo_notification_ring_kernel(bell)) {
        /* The task the doorbell wakes is gone. */
        exo_cap_revoke(0, bell);
        irq_bells[irq_line] = EXO_INVALID_CAP;
    }
}

static int irq_bind(exo_task_t caller, cap_id_t irq, cap_id_t doorbell) {
    const struct exo_cap *irq_cap = exo_cap_lookup(caller, irq, CAP_RIGHT_READ);
    const struct exo_cap *bell_cap = exo_cap_lookup(caller, doorbell, CAP_RIGHT_WRITE);
    if (!irq_cap || irq_cap->type != CAP_IRQ || irq_cap->resource >= EXO_IRQ_LINES ||
        !bell_cap || bell_cap->type != CAP_DOORBELL ||
        (exo_task_t)(bell_cap->resource >> 32) != caller ||
        !arch_irq_line_open((uint32_t)irq_cap->resource)) return -1;
    cap_id_t kernel_bell = exo_cap_mint(0, CAP_DOORBELL, bell_cap->resource, CAP_RIGHT_WRITE);
    if (kernel_bell == EXO_INVALID_CAP) return -1;
    cap_id_t *slot = &irq_bells[irq_cap->resource];
    if (*slot != EXO_INVALID_CAP) exo_cap_revoke(0, *slot);
    *slot = kernel_bell;
    return 0;
}

/*
 * The caller stays RUNNING on this CPU, so a concurrent kill only marks it a
 * zombie and defers reclaiming its frames until it is descheduled. A kernel
 * bounce buffer lets the selected block backend handle noncontiguous user pages.
 * Neither disk_buffer_lock nor the backend lock is held when retaking the BKL.
 */
static int disk_transfer(bool write, uint32_t lba, uint8_t count, uint64_t user_buf) {
#ifndef EXO_ATA_HOLD_BKL /* Benchmark-only switch restoring the pre-Stage-1 behaviour. */
    exo_kernel_unlock();
#endif
    exo_spin_lock(&disk_buffer_lock);
    void *buffer = arch_phys_ptr(disk_buffer_phys);
    size_t bytes = (size_t)count * SECTOR_SIZE;
    if (write) exo_copy_from_user(buffer, user_buf, bytes);
    int status = block_sync_io(lba, count, disk_buffer_phys, write);
    if (status == BLOCK_OK && !write) exo_copy_to_user(user_buf, buffer, bytes);
    exo_spin_unlock(&disk_buffer_lock);
#ifndef EXO_ATA_HOLD_BKL
    exo_kernel_lock();
#endif
    return status == BLOCK_OK ? 0 : (status == BLOCK_ERR_IO ? EXO_DISK_EIO : -1);
}

/* Print `len` bytes of a validated user buffer, up to the first NUL if `text`. The bytes
 * are printed from a kernel copy taken a piece at a time: the task can change its buffer
 * while we read it, and the console must not run inside the user-access window. */
static void print_user(uint64_t user, size_t len, bool text) {
    char piece[64];
    while (len) {
        size_t taken = len < sizeof(piece) ? len : sizeof(piece);
        exo_copy_from_user(piece, user, taken);
        size_t shown = 0;
        while (shown < taken && (!text || piece[shown])) shown++;
        kprint_task_n(piece, shown);
        if (shown < taken) return;
        user += taken;
        len -= taken;
    }
}

/* SYS_CONSOLE_READ: text out of the console log, for a task that is root and holds the
 * right to inspect tasks, because the console carries every task's output and the
 * kernel's own. The caller's position is read once, into a copy; the copy is what the
 * log moves and what is written back. */
static int64_t console_read(exo_task_t caller, uint64_t space, cap_id_t inspect_cap,
                            uint64_t user_position, uint64_t user_out, size_t max) {
    const struct exo_cap *cap = exo_cap_lookup(caller, inspect_cap, CAP_RIGHT_READ);
    uint64_t uid, gid, position;
    if (!cap || cap->type != CAP_INSPECT || !sched_get_identity(caller, &uid, &gid) || uid != 0 ||
        max == 0 || max > SYS_IO_MAX_BYTES ||
        !exo_validate_user_buffer(space, user_position, sizeof(position), true) ||
        !exo_validate_user_buffer(space, user_out, max, true)) return -1;

    exo_copy_from_user(&position, user_position, sizeof(position));
    char piece[64];
    size_t done = 0, taken;
    do {
        size_t wanted = max - done < sizeof(piece) ? max - done : sizeof(piece);
        taken = exo_console_log_read(&position, piece, wanted);
        exo_copy_to_user(user_out + done, piece, taken);
        done += taken;
    } while (taken && done < max);
    exo_copy_to_user(user_position, &position, sizeof(position));
    return (int64_t)done;
}

/* What a task is called when its spawner gives no name. */
#define TASK_NAME_DEFAULT "program"
#define TASK_NAME_SIZE    sizeof(((struct task *)0)->name)

/* The name a spawned task will carry, from the `len` bytes the caller points at: at most
 * 15 of them, read once, ending at a NUL if there is one, with every byte that is not
 * printable ASCII replaced, so that a task listing cannot be made to carry control
 * sequences. No name, or an empty one: TASK_NAME_DEFAULT. False if it cannot be read. */
static bool spawn_name(uint64_t space, uint64_t user_name, uint64_t len, char name[TASK_NAME_SIZE]) {
    static const char unnamed[TASK_NAME_SIZE] = TASK_NAME_DEFAULT;
    size_t taken = 0, end = 0;
    if (user_name && len) {
        taken = len < TASK_NAME_SIZE - 1 ? (size_t)len : TASK_NAME_SIZE - 1;
        if (!exo_validate_user_buffer(space, user_name, taken, false)) return false;
        exo_copy_from_user(name, user_name, taken);
    }
    while (end < taken && name[end]) {
        if ((unsigned char)name[end] < 0x20 || (unsigned char)name[end] >= 0x7F) name[end] = '?';
        end++;
    }
    for (size_t i = end; i < TASK_NAME_SIZE; i++) name[i] = end ? '\0' : unnamed[i];
    return true;
}

/* Another task of the built-in user image, started at another of its entries: how the
 * first task starts the machine's drivers. Only a task that runs that image may ask, and
 * the image is part of the kernel's own. 0 if it may not or the task cannot be made. */
static exo_task_t spawn_builtin(exo_task_t caller, uint64_t space, uint64_t entry,
                                uint64_t user_name, uint64_t name_len) {
    const struct task *task = sched_get_task(caller);
    char name[TASK_NAME_SIZE];
    if (!task || !task->builtin_image || !sched_builtin_entry(entry) ||
        !spawn_name(space, user_name, name_len, name)) return 0;
    return sched_create_user_task(name, (void (*)(void))(uintptr_t)entry, caller);
}

/* Does `caller` hold `authority` as its right to the machine's devices? */
static bool holds_devices(exo_task_t caller, cap_id_t authority) {
    const struct exo_cap *cap = exo_cap_lookup(caller, authority, CAP_RIGHT_READ);
    return cap && cap->type == CAP_DEVICES;
}

/* SYS_DEVICES: the machine's devices, up to `max` of them, into the caller's array; how
 * many, or -1. */
static int64_t list_devices(exo_task_t caller, uint64_t space, cap_id_t authority, uint64_t out,
                            uint64_t max) {
    struct exo_device device;
    unsigned cursor = 0;
    uint64_t count = 0;
    if (!holds_devices(caller, authority) || max > EXO_IRQ_LINES ||
        !exo_validate_user_buffer(space, out, max * sizeof(device), true)) return -1;
    while (count < max && arch_device_next(&cursor, &device))
        exo_copy_to_user(out + count++ * sizeof(device), &device, sizeof(device));
    return (int64_t)count;
}

/* Is this a device whose queue the kernel keeps for the task that drives it
 * (device_queue.h)? Such a device is told addresses to read and write. */
static bool has_kernel_queue(uint32_t kind) {
    return kind == EXO_DEVICE_VIRTIO_INPUT || kind == EXO_DEVICE_VIRTIO_GPU;
}

/* Is `address` in a page that holds the registers of a virtio device, of whatever kind?
 * Whoever maps such a page can tell the device where to read and write, so no task is
 * given one: not for the device itself, and not for another device whose registers
 * happen to lie in the same page. */
static bool in_virtio_page(uint64_t address) {
    struct exo_device device;
    unsigned cursor = 0;
    while (arch_device_next(&cursor, &device)) {
        bool virtio = device.kind == EXO_DEVICE_VIRTIO_MMIO || has_kernel_queue(device.kind);
        if (virtio && device.registers / PAGE_SIZE == address / PAGE_SIZE) return true;
    }
    return false;
}

/* SYS_DEVICE_CAP: a capability of the caller's own for the registers, the interrupt line
 * or the queue of a device in the machine's list, and of nothing else: the authority is
 * over the machine's devices, not over its memory. A device's queue is named by where
 * its registers are, and only a device that has one in the kernel has one to give. The
 * registers of a virtio device are given to nobody. */
static cap_id_t device_cap(exo_task_t caller, cap_id_t authority, uint64_t type, uint64_t resource,
                           uint64_t rights) {
    struct exo_device device;
    unsigned cursor = 0;
    if (!holds_devices(caller, authority) || !resource || !rights || (rights & ~(uint64_t)CAP_RIGHT_ALL) ||
        (type != CAP_MMIO && type != CAP_IRQ && type != CAP_DEVICE_QUEUE) ||
        (type == CAP_MMIO && in_virtio_page(resource))) return EXO_INVALID_CAP;
    while (arch_device_next(&cursor, &device)) {
        if ((type == CAP_IRQ ? (uint64_t)device.irq_line : device.registers) != resource) continue;
        if (type == CAP_DEVICE_QUEUE && !has_kernel_queue(device.kind)) continue;
        return exo_cap_mint(caller, (enum cap_type)type, resource, (uint16_t)rights);
    }
    return EXO_INVALID_CAP;
}

/* SYS_TIME_SLICE: a time slice nobody holds becomes the caller's, if the caller holds the
 * pool of them. Who gets time, and how much, is then the caller's to decide: the slice
 * is passed on like any capability. */
static cap_id_t time_slice(exo_task_t caller, cap_id_t authority) {
    const struct exo_cap *cap = exo_cap_lookup(caller, authority, CAP_RIGHT_READ);
    return cap && cap->type == CAP_TIME_POOL ? sched_slice_take(caller) : EXO_INVALID_CAP;
}

/* Where a program may have a page and may be entered. */
static bool in_user_range(uint64_t vaddr) {
    return vaddr >= USER_CODE_BASE && vaddr < ARCH_USER_VADDR_MAX;
}

/* SYS_TASK_CREATE: an empty task of the caller's, under its own identity or, for root,
 * any. The kernel knows nothing of programs: what the task is to run, the caller puts
 * there (SYS_TASK_MAP). */
static exo_task_t task_create(exo_task_t caller, uint64_t space, uint64_t user_name, uint64_t name_len,
                              uint64_t uid, uint64_t gid) {
    uint64_t own_uid, own_gid;
    char name[TASK_NAME_SIZE];
    if (!sched_get_identity(caller, &own_uid, &own_gid)) return 0;
    if (uid == EXO_OWN_IDENTITY) {
        uid = own_uid;
        gid = own_gid;
    } else if (own_uid != 0) return 0;
    if (!spawn_name(space, user_name, name_len, name)) return 0;
    return sched_create_empty_task(name, uid, gid, caller);
}

static bool task_map(exo_task_t caller, exo_task_t child, cap_id_t frame, uint64_t vaddr, uint64_t rights) {
    uint64_t space = sched_unstarted_space(caller, child);
    return space && in_user_range(vaddr) && vaddr % PAGE_SIZE == 0 && !(rights & ~(uint64_t)CAP_RIGHT_ALL) &&
           exo_cap_place(caller, frame, child, space, vaddr, (uint16_t)rights);
}

bool exo_dispatch_io_syscall(exo_task_t caller, uint64_t caller_space, uint64_t number,
                             struct trapframe *tf) {
    switch (number) {
    case SYS_PRINT: {
        uint64_t user_str = arch_syscall_arg(tf, 0);
        int64_t length = exo_user_string_length(caller_space, user_str, SYS_IO_MAX_BYTES);
        if (length < 0) {
            kprint("[EXO] Rejected SYS_PRINT from invalid user pointer!\n");
            arch_syscall_return(tf, (uint64_t)-1);
            return true;
        }
        print_user(user_str, (size_t)length, true);
        arch_syscall_return(tf, 0);
        return true;
    }

    case SYS_IRQ_WAIT: {
        const struct exo_cap *cap = exo_cap_lookup(caller, (cap_id_t)arch_syscall_arg(tf, 0),
                                                   CAP_RIGHT_READ);
        if (!cap || cap->type != CAP_IRQ || cap->resource >= EXO_IRQ_LINES) {
            arch_syscall_return(tf, (uint64_t)-1);
            return true;
        }
        uint64_t count = irq_pending[cap->resource];
        irq_pending[cap->resource] = 0;
        arch_syscall_return(tf, count);
        return true;
    }

    case SYS_IRQ_BIND: {
        arch_syscall_return(tf, (uint64_t)(int64_t)irq_bind(caller, (cap_id_t)arch_syscall_arg(tf, 0),
                                                            (cap_id_t)arch_syscall_arg(tf, 1)));
        return true;
    }

    case SYS_MEM_INFO: {
        arch_syscall_return(tf, pmm_free_frames());
        return true;
    }

    case SYS_DISK_READ: {
        uint8_t count     = (uint8_t)arch_syscall_arg(tf, 2);
        uint64_t user_buf = arch_syscall_arg(tf, 3);
        const struct exo_cap *cap = exo_cap_lookup(caller, (cap_id_t)arch_syscall_arg(tf, 0),
                                                   CAP_RIGHT_READ);
        if (!cap || cap->type != CAP_DISK || arch_syscall_arg(tf, 1) > 0x0FFFFFFFULL ||
            arch_syscall_arg(tf, 2) == 0 || arch_syscall_arg(tf, 2) > DISK_MAX_SECTORS_PER_IO ||
            arch_syscall_arg(tf, 2) > 0x10000000ULL - arch_syscall_arg(tf, 1) ||
            !exo_validate_user_buffer(caller_space, user_buf, (size_t)count * 512, true)) {
            arch_syscall_return(tf, (uint64_t)-1);
            return true;
        }
        if (block_irq_enabled())
            arch_syscall_return(tf, (uint64_t)(int64_t)disk_transfer_irq(
                                        caller, caller_space, false, arch_syscall_arg(tf, 1), count,
                                        user_buf));
        else
            arch_syscall_return(tf, (uint64_t)(int64_t)disk_transfer(
                                        false, (uint32_t)arch_syscall_arg(tf, 1), count, user_buf));
        return true;
    }

    case SYS_DISK_WRITE: {
        uint32_t lba      = (uint32_t)arch_syscall_arg(tf, 1);
        uint8_t count     = (uint8_t)arch_syscall_arg(tf, 2);
        uint64_t user_buf = arch_syscall_arg(tf, 3);
        const struct exo_cap *cap = exo_cap_lookup(caller, (cap_id_t)arch_syscall_arg(tf, 0),
                                                   CAP_RIGHT_WRITE);
        if (!cap || cap->type != CAP_DISK || arch_syscall_arg(tf, 2) == 0 ||
            arch_syscall_arg(tf, 2) > DISK_MAX_SECTORS_PER_IO ||
            !block_write_allowed(arch_syscall_arg(tf, 1), arch_syscall_arg(tf, 2)) ||
            !exo_validate_user_buffer(caller_space, user_buf, (size_t)count * 512, false)) {
            arch_syscall_return(tf, (uint64_t)-1);
            return true;
        }
        if (block_irq_enabled())
            arch_syscall_return(tf, (uint64_t)(int64_t)disk_transfer_irq(caller, caller_space, true,
                                                                        lba, count, user_buf));
        else
            arch_syscall_return(tf, (uint64_t)(int64_t)disk_transfer(true, lba, count, user_buf));
        return true;
    }


#ifdef EXO_BENCH
    case SYS_SET_AFFINITY:
        arch_syscall_return(tf, arch_syscall_arg(tf, 0) < arch_cpu_count() &&
                                sched_set_affinity(caller, (uint32_t)arch_syscall_arg(tf, 0),
                                                   arch_syscall_arg(tf, 1) != 0)
                                ? arch_cpu_id() : (uint64_t)-1);
        return true;
#endif

    case SYS_TASK_CREATE:
        arch_syscall_return(tf, (uint64_t)task_create(caller, caller_space, arch_syscall_arg(tf, 0),
                                                      arch_syscall_arg(tf, 1), arch_syscall_arg(tf, 2),
                                                      arch_syscall_arg(tf, 3)));
        return true;

    case SYS_TASK_MAP:
        arch_syscall_return(tf, task_map(caller, (exo_task_t)arch_syscall_arg(tf, 0),
                                         (cap_id_t)arch_syscall_arg(tf, 1), arch_syscall_arg(tf, 2),
                                         arch_syscall_arg(tf, 3)) ? 0 : (uint64_t)-1);
        return true;

    case SYS_TASK_START: {
        uint64_t entry = arch_syscall_arg(tf, 1);
        arch_syscall_return(tf, in_user_range(entry) &&
                                sched_start_task(caller, (exo_task_t)arch_syscall_arg(tf, 0), entry)
                                ? 0 : (uint64_t)-1);
        return true;
    }

    case SYS_TASK_DROP:
        arch_syscall_return(tf, sched_drop_task(caller, (exo_task_t)arch_syscall_arg(tf, 0)) ? 0 : (uint64_t)-1);
        return true;

    case SYS_SPAWN_BUILTIN:
        arch_syscall_return(tf, (uint64_t)spawn_builtin(caller, caller_space, arch_syscall_arg(tf, 0),
                                                        arch_syscall_arg(tf, 1), arch_syscall_arg(tf, 2)));
        return true;

    case SYS_DEVICES:
        arch_syscall_return(tf, (uint64_t)list_devices(caller, caller_space, (cap_id_t)arch_syscall_arg(tf, 0),
                                                       arch_syscall_arg(tf, 1), arch_syscall_arg(tf, 2)));
        return true;

    case SYS_DEVICE_CAP:
        arch_syscall_return(tf, (uint64_t)device_cap(caller, (cap_id_t)arch_syscall_arg(tf, 0),
                                                     arch_syscall_arg(tf, 1), arch_syscall_arg(tf, 2),
                                                     arch_syscall_arg(tf, 3)));
        return true;

    case SYS_ALLOWANCE: {
        uint64_t caps = arch_syscall_arg(tf, 1), tasks = arch_syscall_arg(tf, 2);
        arch_syscall_return(tf, caps <= EXO_MAX_CAPS && tasks <= MAX_TASKS &&
                                sched_give_allowance(caller, (exo_task_t)arch_syscall_arg(tf, 0),
                                                     (uint32_t)caps, (uint32_t)tasks)
                                ? 0 : (uint64_t)-1);
        return true;
    }

    case SYS_TIME_SLICE:
        arch_syscall_return(tf, (uint64_t)time_slice(caller, (cap_id_t)arch_syscall_arg(tf, 0)));
        return true;

    case SYS_SET_IDENTITY: {
        uint64_t uid, gid;
        if (!sched_get_identity(caller, &uid, &gid) || uid != 0 ||
            !sched_set_identity(caller, arch_syscall_arg(tf, 0), arch_syscall_arg(tf, 1))) {
            arch_syscall_return(tf, (uint64_t)-1);
            return true;
        }
        arch_syscall_return(tf, 0);
        return true;
    }

    case SYS_PS: {
        cap_id_t inspect_cap = (cap_id_t)arch_syscall_arg(tf, 0);
        uint64_t out_ptr     = arch_syscall_arg(tf, 1);
        size_t max_cnt       = (size_t)arch_syscall_arg(tf, 2);
        bool privileged      = false;

        if (inspect_cap != EXO_INVALID_CAP) {
            const struct exo_cap *cap = exo_cap_lookup(caller, inspect_cap, CAP_RIGHT_READ);
            if (!cap || cap->type != CAP_INSPECT) {
                arch_syscall_return(tf, (uint64_t)-1);
                return true;
            }
            uint64_t uid, gid;
            if (!sched_get_identity(caller, &uid, &gid)) {
                arch_syscall_return(tf, (uint64_t)-1);
                return true;
            }
            privileged = uid == 0;
        }
        if (max_cnt == 0 || max_cnt > 32 ||
            !exo_validate_user_buffer(caller_space, out_ptr, max_cnt * sizeof(struct exo_task_info), true)) {
            arch_syscall_return(tf, (uint64_t)-1);
            return true;
        }
        size_t written = 0;
        struct exo_task_info info;
        for (int slot = 0; written < max_cnt &&
                           sched_next_task_info(caller, privileged, &slot, &info); written++)
            exo_copy_to_user(out_ptr + written * sizeof(info), &info, sizeof(info));
        arch_syscall_return(tf, (uint64_t)written);
        return true;
    }

    case SYS_CAPS: {
        cap_id_t inspect_cap = (cap_id_t)arch_syscall_arg(tf, 0);
        uint64_t out_ptr     = arch_syscall_arg(tf, 1);
        size_t max_cnt       = (size_t)arch_syscall_arg(tf, 2);
        bool privileged      = false;

        if (inspect_cap != EXO_INVALID_CAP) {
            const struct exo_cap *cap = exo_cap_lookup(caller, inspect_cap, CAP_RIGHT_READ);
            if (!cap || cap->type != CAP_INSPECT) {
                arch_syscall_return(tf, (uint64_t)-1);
                return true;
            }
            uint64_t uid, gid;
            if (!sched_get_identity(caller, &uid, &gid)) {
                arch_syscall_return(tf, (uint64_t)-1);
                return true;
            }
            privileged = uid == 0;
        }
        if (max_cnt == 0 || max_cnt > 128 ||
            !exo_validate_user_buffer(caller_space, out_ptr, max_cnt * sizeof(struct exo_cap_info), true)) {
            arch_syscall_return(tf, (uint64_t)-1);
            return true;
        }
        size_t written = 0;
        struct exo_cap_info info;
        for (size_t slot = 0; written < max_cnt &&
                              exo_cap_next_info(caller, privileged, &slot, &info); written++)
            exo_copy_to_user(out_ptr + written * sizeof(info), &info, sizeof(info));
        arch_syscall_return(tf, (uint64_t)written);
        return true;
    }

    case SYS_GETPID: {
        arch_syscall_return(tf, (uint64_t)caller);
        return true;
    }

    case SYS_ENTROPY: {
        /* For a program's stack canary: no architecture's user mode has to have a
         * random-number instruction of its own. */
        arch_syscall_return(tf, exo_get_random64());
        return true;
    }

    case SYS_TICKS: {
        /* From the kernel clock, not a count of timer interrupts: it keeps time while
         * interrupts are off or the timer is stopped. */
        arch_syscall_return(tf, arch_clock_us() / (1000000ULL / EXO_TICK_HZ));
        return true;
    }

    case SYS_TASK_ALIVE: {
        arch_syscall_return(tf,
                            sched_get_task_slot((exo_task_t)arch_syscall_arg(tf, 0)) >= 0 ? 1 : 0);
        return true;
    }

    case SYS_KILL: {
        cap_id_t inspect_cap = (cap_id_t)arch_syscall_arg(tf, 0);
        exo_task_t target    = (exo_task_t)arch_syscall_arg(tf, 1);

        const struct exo_cap *cap = exo_cap_lookup(caller, inspect_cap, CAP_RIGHT_READ);
        if (!cap || cap->type != CAP_INSPECT || target == caller || target <= 1) {
            arch_syscall_return(tf, (uint64_t)-1);
            return true;
        }
        uint64_t uid, gid, target_uid, target_gid;
        if (!sched_get_identity(caller, &uid, &gid) ||
            !sched_get_identity(target, &target_uid, &target_gid) ||
            (uid != 0 && uid != target_uid)) {
            arch_syscall_return(tf, (uint64_t)-1);
            return true;
        }
        arch_syscall_return(tf, sched_kill_task(caller, target) ? 0 : (uint64_t)-1);
        return true;
    }

    case SYS_WRITE: {
        uint64_t fd       = arch_syscall_arg(tf, 0);
        uint64_t user_buf = arch_syscall_arg(tf, 1);
        size_t len        = (size_t)arch_syscall_arg(tf, 2);

        if (fd != 1 || len == 0 || len > SYS_IO_MAX_BYTES ||
            !exo_validate_user_buffer(caller_space, user_buf, len, false)) {
            arch_syscall_return(tf, (uint64_t)-1);
            return true;
        }
        print_user(user_buf, len, false);
        arch_syscall_return(tf, (uint64_t)len);
        return true;
    }

    case SYS_CONSOLE_READ:
        arch_syscall_return(tf, (uint64_t)console_read(caller, caller_space, (cap_id_t)arch_syscall_arg(tf, 0),
                                                       arch_syscall_arg(tf, 1), arch_syscall_arg(tf, 2),
                                                       (size_t)arch_syscall_arg(tf, 3)));
        return true;

    default:
        return false;
    }
}
