#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../ports/inbound/syscall_io.c"
#include "../core/console/console_log.c"
#include "test_frame_arch.h"

static struct task task;
static struct trapframe frame;
static struct block_irq_req *submitted;
static _Alignas(4096) uint8_t staging[4096];
static uint8_t user_buffer[1024];
static bool pin_ok, staging_allocated, valid_buffer;
static int submit_status;
static unsigned unpinned, freed;

int sched_get_task_slot(exo_task_t id) {
    return id == task.id && task.state != TASK_ZOMBIE ? 0 : -1;
}
struct task *sched_get_task(exo_task_t id) {
    return sched_get_task_slot(id) == 0 ? &task : 0;
}
uint64_t sched_begin_block_io(exo_task_t id) {
    if (sched_get_task_slot(id) < 0 || task.state != TASK_RUNNABLE) return 0;
    task.state = TASK_BLOCK_IO;
    task.io_in_flight = true;
    return ++task.io_generation;
}
bool sched_cancel_block_io(exo_task_t id, uint64_t generation) {
    if (task.id != id || !task.io_in_flight || task.io_generation != generation) return false;
    task.state = TASK_RUNNABLE;
    task.io_in_flight = false;
    return true;
}
bool sched_complete_block_io(exo_task_t id, uint64_t generation, int status) {
    if (task.id != id || !task.io_in_flight || task.io_generation != generation) return false;
    task.io_in_flight = false;
    if (task.state != TASK_ZOMBIE) {
        task.state = TASK_RUNNABLE;
        arch_syscall_return(&frame, (uint64_t)(int64_t)status);
    }
    return true;
}
enum exo_dma_pin_result exo_cap_pin_dma_range(exo_task_t owner, uint64_t space,
                                             uint64_t vaddr, size_t length, bool writes,
                                             struct exo_dma_segment *segments,
                                             size_t capacity, size_t *count) {
    (void)owner; (void)space; (void)writes;
    assert(capacity);
    *count = 0;
    if (!pin_ok) return EXO_DMA_PIN_INVALID;
    segments[0] = (struct exo_dma_segment){1, vaddr, length};
    *count = 1;
    return EXO_DMA_PIN_OK;
}
bool exo_cap_unpin_dma_range(struct exo_dma_segment *segments, size_t *count) {
    (void)segments;
    unpinned += (unsigned)*count;
    *count = 0;
    return true;
}
uint64_t pmm_alloc_frame(void) {
    assert(!staging_allocated);
    staging_allocated = true;
    return (uint64_t)(uintptr_t)staging;
}
void pmm_free_frame(uint64_t phys) {
    assert(staging_allocated && phys == (uint64_t)(uintptr_t)staging);
    staging_allocated = false;
    freed++;
}

/* What the console was given, for the SYS_PRINT and SYS_WRITE tests. A task's text goes
 * to the console as a task's, never as the kernel's own. */
static char printed[600];
static size_t printed_len;
static bool printed_as_kernel;
void kprint_task_n(const char *text, size_t len) {
    assert(printed_len + len <= sizeof(printed));
    memcpy(printed + printed_len, text, len);
    printed_len += len;
}
void kprint_n(const char *text, size_t len) {
    (void)text; (void)len;
    printed_as_kernel = true;
}

static void test_print_user(void) {
    static char text[SYS_IO_MAX_BYTES];
    for (size_t i = 0; i < sizeof(text); i++) text[i] = (char)('a' + i % 26);

    /* SYS_WRITE: every byte, a NUL included, across several pieces. */
    text[70] = '\0';
    print_user((uintptr_t)text, 150, false);
    assert(printed_len == 150 && memcmp(printed, text, 150) == 0);

    /* SYS_PRINT: the length the validator measured, and no further. */
    printed_len = 0;
    text[70] = 'x';
    print_user((uintptr_t)text, 150, true);
    assert(printed_len == 150 && memcmp(printed, text, 150) == 0);

    /* A NUL the task wrote after validation ends the output early. It is not printed,
     * and nothing after it is read as part of the string. */
    printed_len = 0;
    text[70] = '\0';
    print_user((uintptr_t)text, 150, true);
    assert(printed_len == 70 && memcmp(printed, text, 70) == 0);
    assert(!printed_as_kernel);
}
int block_submit_irq(struct block_irq_req *req) {
    submitted = req;
    return submit_status;
}
/* User memory: all of it valid or none, but for one address that is refused whatever the
 * rest is, and memory that may be read and not written. What was last asked about each
 * of two addresses is kept, for the test of the call that names two. */
static uint64_t refused_address;
static bool memory_read_only;
static struct { uint64_t addr; size_t len; bool write; } asked[2];
bool exo_validate_user_buffer(uint64_t space, uint64_t addr, size_t len, bool write) {
    (void)space;
    asked[1] = asked[0];
    asked[0].addr = addr, asked[0].len = len, asked[0].write = write;
    if (refused_address && addr == refused_address) return false;
    if (write && memory_read_only) return false;
    return valid_buffer;
}
static unsigned kernel_lines;
void kprint(const char *text) { (void)text; kernel_lines++; }

/* A three-entry capability table for the IRQ doorbell tests. */
enum { IRQ_CAP = 11, BELL_CAP = 12, FOREIGN_BELL_CAP = 13, DEVICES_CAP = 14, WEAK_DEVICES_CAP = 15,
       POOL_CAP = 16, WEAK_POOL_CAP = 17, INSPECT_CAP = 18, WEAK_INSPECT_CAP = 19, OTHERS_INSPECT_CAP = 20, FIRST_KERNEL_BELL = 100, FIRST_DEVICE_CAP = 500,
       A_SLICE = 900 };
static struct exo_cap test_caps[] = {
    {.id = IRQ_CAP, .owner = 7, .type = CAP_IRQ, .rights = CAP_RIGHT_READ, .resource = 1},
    {.id = BELL_CAP, .owner = 7, .type = CAP_DOORBELL, .rights = CAP_RIGHT_ALL,
     .resource = ((uint64_t)7 << 32) | 3},
    {.id = FOREIGN_BELL_CAP, .owner = 7, .type = CAP_DOORBELL, .rights = CAP_RIGHT_ALL,
     .resource = ((uint64_t)8 << 32) | 0},
    {.id = DEVICES_CAP, .owner = 7, .type = CAP_DEVICES, .rights = CAP_RIGHT_READ},
    {.id = WEAK_DEVICES_CAP, .owner = 7, .type = CAP_DEVICES, .rights = CAP_RIGHT_GRANT},
    {.id = POOL_CAP, .owner = 7, .type = CAP_TIME_POOL, .rights = CAP_RIGHT_READ | CAP_RIGHT_GRANT},
    {.id = WEAK_POOL_CAP, .owner = 7, .type = CAP_TIME_POOL, .rights = CAP_RIGHT_GRANT},
    {.id = INSPECT_CAP, .owner = 7, .type = CAP_INSPECT, .rights = CAP_RIGHT_READ},
    {.id = WEAK_INSPECT_CAP, .owner = 7, .type = CAP_INSPECT, .rights = CAP_RIGHT_GRANT},
    {.id = OTHERS_INSPECT_CAP, .owner = 8, .type = CAP_INSPECT, .rights = CAP_RIGHT_READ},
};
/* Who the one task is. */
static uint64_t task_uid;
static bool identity_known = true;
bool sched_get_identity(exo_task_t id, uint64_t *uid, uint64_t *gid) {
    if (id != task.id || !identity_known) return false;
    *uid = task_uid;
    *gid = 0;
    return true;
}
/* The scheduler's slices: who was last given one, and how many were. */
static exo_task_t slice_taker;
static unsigned slices_taken;
cap_id_t sched_slice_take(exo_task_t holder) {
    slice_taker = holder;
    slices_taken++;
    return A_SLICE;
}
static cap_id_t next_kernel_bell = FIRST_KERNEL_BELL, last_rung, last_revoked;
static uint64_t kernel_bell_resource;
static unsigned rings, revocations;
static bool bell_target_alive;

const struct exo_cap *exo_cap_lookup(exo_task_t caller, cap_id_t id, uint16_t rights) {
    for (size_t i = 0; i < sizeof(test_caps) / sizeof(test_caps[0]); i++)
        if (test_caps[i].id == id && test_caps[i].owner == caller &&
            (test_caps[i].rights & rights) == rights) return &test_caps[i];
    return 0;
}
/* What the last capability made for a task was: only SYS_DEVICE_CAP makes one here. */
static struct exo_cap device_mint;
static cap_id_t next_device_cap = FIRST_DEVICE_CAP;
cap_id_t exo_cap_mint(exo_task_t owner, enum cap_type type, uint64_t resource, uint16_t rights) {
    if (owner != 0) {
        device_mint = (struct exo_cap){.owner = owner, .type = type, .resource = resource, .rights = rights};
        return next_device_cap++;
    }
    assert(type == CAP_DOORBELL && rights == CAP_RIGHT_WRITE);
    kernel_bell_resource = resource;
    return next_kernel_bell++;
}

/* The machine: which lines it routes to tasks, and its devices. */
static bool line_opens = true;
static uint32_t last_opened;
static unsigned lines_opened;
bool arch_irq_line_open(uint32_t line) {
    last_opened = line;
    lines_opened++;
    return line_opens;
}
static const struct exo_device machine[] = {
    {EXO_DEVICE_SERIAL_16550, 10, 0x10000000},
    {EXO_DEVICE_VIRTIO_MMIO, 7, 0x10007000},
    {EXO_DEVICE_PS2_KEYBOARD, 1, 0},
    {EXO_DEVICE_VGA_TEXT, 0, 0xB8000},
    {EXO_DEVICE_VIRTIO_INPUT, 12, 0x10009000},
    {EXO_DEVICE_VIRTIO_GPU, 13, 0x10009200}, /* in the page of the device before it */
    {EXO_DEVICE_SERIAL_PL011, 14, 0x10009400}, /* a port whose registers lie in a virtio device's page */
};
bool arch_device_next(unsigned *cursor, struct exo_device *out) {
    if (*cursor >= sizeof(machine) / sizeof(machine[0])) return false;
    *out = machine[(*cursor)++];
    return true;
}

/* The built-in user image is 0x3000 bytes here. */
bool sched_builtin_entry(uint64_t entry) {
    return entry >= USER_CODE_BASE && entry < USER_CODE_BASE + 0x3000;
}
static uint64_t started_entry;
static char started_name[TASK_NAME_SIZE];
static unsigned started;
exo_task_t sched_create_user_task(const char *name, void (*entry)(void), exo_task_t spawner) {
    assert(spawner == task.id);
    started_entry = (uint64_t)(uintptr_t)entry;
    memcpy(started_name, name, TASK_NAME_SIZE);
    started++;
    return 42;
}
bool exo_cap_revoke(exo_task_t caller, cap_id_t id) {
    assert(caller == 0);
    last_revoked = id;
    revocations++;
    return true;
}
bool exo_notification_ring_kernel(cap_id_t doorbell) {
    last_rung = doorbell;
    rings++;
    return bell_target_alive;
}

/* A bound IRQ line rings its driver's doorbell; the count is still read separately. */
static void test_irq_doorbell(void) {
    bell_target_alive = true;
    exo_irq_notify(1); /* nothing bound yet: counted, nobody rung */
    assert(irq_pending[1] == 1 && rings == 0);

    assert(irq_bind(7, BELL_CAP, BELL_CAP) == -1);         /* not an IRQ capability */
    assert(irq_bind(7, IRQ_CAP, IRQ_CAP) == -1);           /* not a doorbell */
    assert(irq_bind(7, IRQ_CAP, FOREIGN_BELL_CAP) == -1);  /* a doorbell that wakes another task */
    assert(irq_bind(8, IRQ_CAP, BELL_CAP) == -1);          /* not the caller's capabilities */
    assert(next_kernel_bell == FIRST_KERNEL_BELL && irq_bells[1] == EXO_INVALID_CAP);
    /* A refused binding has not touched the interrupt controller. */
    assert(lines_opened == 0);

    /* A line the machine does not route to tasks cannot be bound, and costs nothing. */
    line_opens = false;
    assert(irq_bind(7, IRQ_CAP, BELL_CAP) == -1 && last_opened == 1);
    assert(next_kernel_bell == FIRST_KERNEL_BELL && irq_bells[1] == EXO_INVALID_CAP);
    line_opens = true;

    assert(irq_bind(7, IRQ_CAP, BELL_CAP) == 0);
    assert(irq_bells[1] == FIRST_KERNEL_BELL && kernel_bell_resource == test_caps[1].resource);
    exo_irq_notify(1);
    exo_irq_notify(1);
    assert(irq_pending[1] == 3 && rings == 2 && last_rung == FIRST_KERNEL_BELL);
    exo_irq_notify(2); /* another line is not affected */
    assert(rings == 2 && irq_pending[2] == 1);
    /* A line beyond the PC's sixteen is like any other, up to the last there are books
     * for; one beyond those is dropped, and said to be. */
    unsigned said = kernel_lines;
    exo_irq_notify(16);
    exo_irq_notify(300);
    exo_irq_notify(EXO_IRQ_LINES - 1);
    assert(irq_pending[16] == 1 && irq_pending[300] == 1 && irq_pending[EXO_IRQ_LINES - 1] == 1 &&
           kernel_lines == said);
    exo_irq_notify(EXO_IRQ_LINES);
    exo_irq_notify(EXO_IRQ_LINES + 1 + 256); /* not line 1 by its low byte */
    exo_irq_notify(UINT32_MAX);
    assert(kernel_lines == said + 3 && irq_pending[1] == 3 && rings == 2);

    /* Binding again replaces, and releases, the previous kernel doorbell. */
    assert(irq_bind(7, IRQ_CAP, BELL_CAP) == 0);
    assert(irq_bells[1] == FIRST_KERNEL_BELL + 1 && revocations == 1 &&
           last_revoked == FIRST_KERNEL_BELL);

    /* Once the task the doorbell wakes is gone, the binding is dropped. */
    bell_target_alive = false;
    exo_irq_notify(1);
    assert(rings == 3 && revocations == 2 && last_revoked == FIRST_KERNEL_BELL + 1 &&
           irq_bells[1] == EXO_INVALID_CAP);
    exo_irq_notify(1);
    assert(rings == 3 && irq_pending[1] == 5);
}

static void reset(void) {
    task = (struct task){.id = 7, .state = TASK_RUNNABLE, .space = 1};
    frame = (struct trapframe){0};
    submitted = 0;
    pin_ok = false;
    valid_buffer = true;
    submit_status = BLOCK_OK;
    unpinned = freed = 0;
    memset(user_buffer, 0, sizeof(user_buffer));
}

/* The scheduler's and the capability table's part in putting a task together: what the
 * syscall layer asked of them. Task 9 is the caller's and not started; no other is. */
enum { NEW_TASK = 9, NEW_SPACE = 0x9000, IMAGE_FRAME = 21 };
static struct { unsigned count; char name[TASK_NAME_SIZE]; uint64_t uid, gid; } made;
static struct { unsigned count; uint64_t vaddr; uint16_t rights; } placed;
static struct { unsigned count; uint64_t entry; } begun;
static unsigned given_up;
static bool place_fails;
exo_task_t sched_create_empty_task(const char *name, uint64_t uid, uint64_t gid, exo_task_t spawner) {
    assert(spawner == task.id);   /* the task that asked is the one that pays for it */
    made.count++;
    memcpy(made.name, name, TASK_NAME_SIZE);
    made.uid = uid, made.gid = gid;
    return NEW_TASK;
}
uint64_t sched_unstarted_space(exo_task_t spawner, exo_task_t id) {
    return spawner == task.id && id == NEW_TASK ? NEW_SPACE : 0;
}
bool sched_start_task(exo_task_t spawner, exo_task_t id, uint64_t entry) {
    if (!sched_unstarted_space(spawner, id)) return false;
    begun.count++;
    begun.entry = entry;
    return true;
}
bool sched_drop_task(exo_task_t spawner, exo_task_t id) {
    if (!sched_unstarted_space(spawner, id)) return false;
    given_up++;
    return true;
}
bool exo_cap_place(exo_task_t caller, cap_id_t id, exo_task_t child, uint64_t child_space,
                   uint64_t vaddr, uint16_t rights) {
    assert(caller == task.id && id == IMAGE_FRAME && child == NEW_TASK && child_space == NEW_SPACE);
    if (place_fails) return false;
    placed.count++;
    placed.vaddr = vaddr, placed.rights = rights;
    return true;
}

/* What the dispatcher's other calls need. None of them is made through it here. */
exo_spinlock_t exo_kernel_lock_word;
void arch_cpu_pause(void) { abort(); }
uint64_t arch_clock_us(void) { abort(); }
uint64_t exo_get_random64(void) { abort(); }
uint64_t pmm_free_frames(void) { abort(); }
bool block_irq_enabled(void) { abort(); }
int block_sync_io(uint64_t lba, uint32_t count, uint64_t phys, bool write) {
    (void)lba; (void)count; (void)phys; (void)write; abort();
}
int64_t exo_user_string_length(uint64_t space, uint64_t vaddr, size_t max) {
    (void)space; (void)vaddr; (void)max; abort();
}
bool exo_cap_next_info(exo_task_t caller, bool all, size_t *slot, struct exo_cap_info *out) {
    (void)caller; (void)all; (void)slot; (void)out; abort();
}
bool sched_next_task_info(exo_task_t caller, bool all, int *slot, struct exo_task_info *out) {
    (void)caller; (void)all; (void)slot; (void)out; abort();
}
bool sched_give_allowance(exo_task_t spawner, exo_task_t child, uint32_t caps, uint32_t count) {
    (void)spawner; (void)child; (void)caps; (void)count; abort();
}
bool sched_kill_task(exo_task_t killer, exo_task_t target) { (void)killer; (void)target; abort(); }
bool sched_set_identity(exo_task_t id, uint64_t uid, uint64_t gid) { (void)id; (void)uid; (void)gid; abort(); }

/* A syscall as the caller makes it. */
static uint64_t syscall_of(uint64_t number, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    struct trapframe tf = test_syscall_frame(number, a, b, c, d);
    assert(exo_dispatch_io_syscall(task.id, 1, number, &tf));
    return test_syscall_result(&tf);
}

static void test_putting_a_task_together(void) {
    const uint64_t name = (uintptr_t)"prog.elf", no = UINT64_MAX;
    valid_buffer = true;

    /* Its own identity for who asks for that, and any for root alone. */
    task_uid = 1000;
    assert(syscall_of(SYS_TASK_CREATE, name, 8, EXO_OWN_IDENTITY, 55) == NEW_TASK);
    assert(made.count == 1 && made.uid == 1000 && made.gid == 0 && strcmp(made.name, "prog.elf") == 0);
    assert(syscall_of(SYS_TASK_CREATE, name, 8, 0, 0) == 0);
    assert(syscall_of(SYS_TASK_CREATE, name, 8, 1000, 0) == 0);   /* said aloud, even its own */
    assert(made.count == 1);
    task_uid = 0;
    assert(syscall_of(SYS_TASK_CREATE, name, 8, 1000, 2000) == NEW_TASK);
    assert(made.count == 2 && made.uid == 1000 && made.gid == 2000);
    assert(syscall_of(SYS_TASK_CREATE, 0, 0, EXO_OWN_IDENTITY, 0) == NEW_TASK);
    assert(made.uid == 0 && strcmp(made.name, TASK_NAME_DEFAULT) == 0);
    /* A name that cannot be read, or a caller that is nobody: nothing is made. */
    valid_buffer = false;
    assert(syscall_of(SYS_TASK_CREATE, name, 8, EXO_OWN_IDENTITY, 0) == 0);
    valid_buffer = true;
    identity_known = false;
    assert(syscall_of(SYS_TASK_CREATE, name, 8, EXO_OWN_IDENTITY, 0) == 0);
    identity_known = true;
    assert(made.count == 3);

    /* A page, at a page's address where a program may be, with rights there are. */
    const uint16_t code = CAP_RIGHT_READ | CAP_RIGHT_EXEC;
    assert(syscall_of(SYS_TASK_MAP, NEW_TASK, IMAGE_FRAME, USER_CODE_BASE, code) == 0);
    assert(placed.count == 1 && placed.vaddr == USER_CODE_BASE && placed.rights == code);
    assert(syscall_of(SYS_TASK_MAP, NEW_TASK, IMAGE_FRAME, ARCH_USER_VADDR_MAX - PAGE_SIZE, code) == 0);
    assert(placed.count == 2);
    assert(syscall_of(SYS_TASK_MAP, NEW_TASK, IMAGE_FRAME, ARCH_USER_VADDR_MAX, code) == no);
    assert(syscall_of(SYS_TASK_MAP, NEW_TASK, IMAGE_FRAME, USER_CODE_BASE - PAGE_SIZE, code) == no);
    assert(syscall_of(SYS_TASK_MAP, NEW_TASK, IMAGE_FRAME, 0, code) == no);
    assert(syscall_of(SYS_TASK_MAP, NEW_TASK, IMAGE_FRAME, USER_CODE_BASE + 8, code) == no);
    assert(syscall_of(SYS_TASK_MAP, NEW_TASK, IMAGE_FRAME, USER_CODE_BASE, CAP_RIGHT_ALL + 1) == no);
    assert(syscall_of(SYS_TASK_MAP, NEW_TASK, IMAGE_FRAME, USER_CODE_BASE, 0x10000 | code) == no);
    assert(syscall_of(SYS_TASK_MAP, 8, IMAGE_FRAME, USER_CODE_BASE, code) == no);       /* not its own */
    assert(syscall_of(SYS_TASK_MAP, task.id, IMAGE_FRAME, USER_CODE_BASE, code) == no); /* itself */
    place_fails = true;
    assert(syscall_of(SYS_TASK_MAP, NEW_TASK, IMAGE_FRAME, USER_CODE_BASE, code) == no);
    place_fails = false;
    assert(placed.count == 2);

    /* Started where a program may be, and given up, by who made it. */
    assert(syscall_of(SYS_TASK_START, NEW_TASK, USER_CODE_BASE - 1, 0, 0) == no);
    assert(syscall_of(SYS_TASK_START, NEW_TASK, ARCH_USER_VADDR_MAX, 0, 0) == no);
    assert(syscall_of(SYS_TASK_START, 8, USER_CODE_BASE, 0, 0) == no && begun.count == 0);
    assert(syscall_of(SYS_TASK_START, NEW_TASK, USER_CODE_BASE + 16, 0, 0) == 0);
    assert(begun.count == 1 && begun.entry == USER_CODE_BASE + 16);
    assert(syscall_of(SYS_TASK_DROP, 8, 0, 0, 0) == no && given_up == 0);
    assert(syscall_of(SYS_TASK_DROP, NEW_TASK, 0, 0, 0) == 0 && given_up == 1);
}

/* The name of a spawned task: the caller's, bounded, read once, made printable. */
static void test_spawn_name(void) {
    char name[TASK_NAME_SIZE];
    valid_buffer = true;

    assert(spawn_name(1, (uintptr_t)"hello.elf", 9, name) && strcmp(name, "hello.elf") == 0);
    /* No name, an empty one, or a length of zero: the default. */
    assert(spawn_name(1, 0, 9, name) && strcmp(name, TASK_NAME_DEFAULT) == 0);
    assert(spawn_name(1, (uintptr_t)"x", 0, name) && strcmp(name, TASK_NAME_DEFAULT) == 0);
    assert(spawn_name(1, (uintptr_t)"", 1, name) && strcmp(name, TASK_NAME_DEFAULT) == 0);
    /* Longer than a task's name: the first 15 characters, and only those are read. */
    assert(spawn_name(1, (uintptr_t)"a_very_long_program_name.elf", 28, name) &&
           strcmp(name, "a_very_long_pro") == 0);
    /* A length beyond any name: the kernel reads 15 bytes, so the caller owns that many. */
    static const char padded[TASK_NAME_SIZE] = "abc";
    assert(spawn_name(1, (uintptr_t)padded, UINT64_MAX, name) && strcmp(name, "abc") == 0);
    /* A NUL ends it early; nothing after it is kept. */
    assert(spawn_name(1, (uintptr_t)"ab\0cd", 5, name) && strcmp(name, "ab") == 0 && name[3] == 0);
    /* Control characters and bytes above ASCII cannot reach a task listing. */
    assert(spawn_name(1, (uintptr_t)"a\033[2J\tb\x7f\xc3", 9, name) &&
           strcmp(name, "a?[2J?b??") == 0);
    /* A name that cannot be read fails the spawn instead of being guessed. */
    valid_buffer = false;
    assert(!spawn_name(1, (uintptr_t)"hello.elf", 9, name));
    valid_buffer = true;
}

/* The first task's three calls: the machine's devices, a capability for one, and another
 * task of the built-in image. */
static void test_machine_handed_to_init(void) {
    struct exo_device list[8];
    valid_buffer = true;

    /* The list, to the holder of the right to the machine's devices and to nobody else. */
    memset(list, 0xEE, sizeof(list));
    assert(list_devices(7, 1, DEVICES_CAP, (uintptr_t)list, 8) == 7);
    assert(memcmp(list, machine, sizeof(machine)) == 0 && list[7].kind == 0xEEEEEEEE);
    assert(list_devices(7, 1, DEVICES_CAP, (uintptr_t)list, 0) == 0);
    memset(list, 0xEE, sizeof(list));
    assert(list_devices(7, 1, DEVICES_CAP, (uintptr_t)list, 2) == 2 && list[2].kind == 0xEEEEEEEE);
    assert(list_devices(7, 1, IRQ_CAP, (uintptr_t)list, 8) == -1);          /* another kind of capability */
    assert(list_devices(7, 1, WEAK_DEVICES_CAP, (uintptr_t)list, 8) == -1); /* without the right to read */
    assert(list_devices(8, 1, DEVICES_CAP, (uintptr_t)list, 8) == -1);      /* someone else's */
    assert(list_devices(7, 1, DEVICES_CAP, (uintptr_t)list, UINT64_MAX) == -1);
    valid_buffer = false;
    assert(list_devices(7, 1, DEVICES_CAP, (uintptr_t)list, 8) == -1);
    valid_buffer = true;

    /* A capability for a listed device's registers or line, the caller's, as asked. */
    const uint16_t all = CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT;
    assert(device_cap(7, DEVICES_CAP, CAP_MMIO, 0x10000000, all) == FIRST_DEVICE_CAP);
    assert(device_mint.owner == 7 && device_mint.type == CAP_MMIO && device_mint.resource == 0x10000000 &&
           device_mint.rights == all);
    assert(device_cap(7, DEVICES_CAP, CAP_IRQ, 10, CAP_RIGHT_READ) == FIRST_DEVICE_CAP + 1);
    assert(device_mint.type == CAP_IRQ && device_mint.resource == 10 && device_mint.rights == CAP_RIGHT_READ);
    assert(device_cap(7, DEVICES_CAP, CAP_IRQ, 1, CAP_RIGHT_READ) == FIRST_DEVICE_CAP + 2);
    assert(device_cap(7, DEVICES_CAP, CAP_MMIO, 0xB8000, all) == FIRST_DEVICE_CAP + 3);
    /* A device that is told addresses has its queue in the kernel, and a capability for
     * that queue: named by where the device's registers are. */
    assert(device_cap(7, DEVICES_CAP, CAP_DEVICE_QUEUE, 0x10009000, CAP_RIGHT_WRITE) == FIRST_DEVICE_CAP + 4);
    assert(device_mint.owner == 7 && device_mint.type == CAP_DEVICE_QUEUE && device_mint.resource == 0x10009000 &&
           device_mint.rights == CAP_RIGHT_WRITE);
    assert(device_cap(7, DEVICES_CAP, CAP_DEVICE_QUEUE, 0x10009200, all) == FIRST_DEVICE_CAP + 5);
    assert(device_mint.type == CAP_DEVICE_QUEUE && device_mint.resource == 0x10009200);

    /* And for nothing else: memory that is no listed device's, a line that is none's, a
     * line taken for an address or an address for a line, the "none" of a device without
     * registers or without a line, any other kind of capability, no rights or unknown
     * ones, and anyone without the authority. */
#define REFUSED(...) assert(device_cap(__VA_ARGS__) == EXO_INVALID_CAP && next_device_cap == FIRST_DEVICE_CAP + 6)
    REFUSED(7, DEVICES_CAP, CAP_MMIO, 0x80200000, all);
    REFUSED(7, DEVICES_CAP, CAP_MMIO, 0x10007000 + 0x1000, all);
    REFUSED(7, DEVICES_CAP, CAP_IRQ, 8, CAP_RIGHT_READ);
    REFUSED(7, DEVICES_CAP, CAP_MMIO, 10, all);
    REFUSED(7, DEVICES_CAP, CAP_IRQ, 0x10007000, CAP_RIGHT_READ);
    REFUSED(7, DEVICES_CAP, CAP_MMIO, 0, all);
    REFUSED(7, DEVICES_CAP, CAP_IRQ, 0, CAP_RIGHT_READ);
    REFUSED(7, DEVICES_CAP, CAP_FRAME, 0x10007000, all);
    REFUSED(7, DEVICES_CAP, CAP_DISK, 10, all);
    REFUSED(7, DEVICES_CAP, CAP_DEVICES, 10, all);
    REFUSED(7, DEVICES_CAP, CAP_MMIO, 0x10000000, 0);
    REFUSED(7, DEVICES_CAP, CAP_MMIO, 0x10000000, CAP_RIGHT_ALL + 1);
    REFUSED(7, DEVICES_CAP, CAP_MMIO, 0x10000000, 1ULL << 16 | CAP_RIGHT_READ);
    REFUSED(7, IRQ_CAP, CAP_MMIO, 0x10000000, all);
    REFUSED(7, WEAK_DEVICES_CAP, CAP_MMIO, 0x10000000, all);
    REFUSED(8, DEVICES_CAP, CAP_MMIO, 0x10000000, all);
    /* The registers of a virtio device are given to nobody: not of one the kernel keeps
     * a queue for, not of one of a kind the list has no name for, and not those of
     * another device that lies in a virtio device's page. */
    REFUSED(7, DEVICES_CAP, CAP_MMIO, 0x10009000, all);
    REFUSED(7, DEVICES_CAP, CAP_MMIO, 0x10009200, all);
    REFUSED(7, DEVICES_CAP, CAP_MMIO, 0x10007000, all);
    REFUSED(7, DEVICES_CAP, CAP_MMIO, 0x10009400, all);
    /* A queue: only of a device that has one in the kernel. Not of a serial port, a
     * display's cells, a virtio device of a kind the list has no name for, a device's
     * line, or an address in a device's page that is not the device's own. */
    REFUSED(7, DEVICES_CAP, CAP_DEVICE_QUEUE, 0x10000000, all);
    REFUSED(7, DEVICES_CAP, CAP_DEVICE_QUEUE, 0xB8000, all);
    REFUSED(7, DEVICES_CAP, CAP_DEVICE_QUEUE, 0x10007000, all);
    REFUSED(7, DEVICES_CAP, CAP_DEVICE_QUEUE, 12, all);
    REFUSED(7, DEVICES_CAP, CAP_DEVICE_QUEUE, 0x10009400, all);
    REFUSED(7, DEVICES_CAP, CAP_DEVICE_QUEUE, 0, all);
    REFUSED(7, DEVICES_CAP, CAP_DEVICE_QUEUE, 0x10009000, 0);
    REFUSED(7, WEAK_DEVICES_CAP, CAP_DEVICE_QUEUE, 0x10009000, all);
    REFUSED(8, DEVICES_CAP, CAP_DEVICE_QUEUE, 0x10009000, all);
#undef REFUSED

    /* A time slice, the caller's own, for the holder of the pool of them and nobody
     * else: not for another kind of capability, the pool without the right to read it,
     * somebody else's pool, or no capability at all. */
    assert(time_slice(7, POOL_CAP) == A_SLICE && slice_taker == 7 && slices_taken == 1);
    assert(time_slice(7, DEVICES_CAP) == EXO_INVALID_CAP);
    assert(time_slice(7, WEAK_POOL_CAP) == EXO_INVALID_CAP);
    assert(time_slice(8, POOL_CAP) == EXO_INVALID_CAP);
    assert(time_slice(7, EXO_INVALID_CAP) == EXO_INVALID_CAP && slices_taken == 1);

    /* Another task of the built-in image, at an entry inside it, named by the caller. */
    reset();
    task.builtin_image = true;
    assert(spawn_builtin(7, 1, USER_CODE_BASE + 0x2FFE, (uintptr_t)"virtio_kbd", 10) == 42);
    assert(started == 1 && started_entry == USER_CODE_BASE + 0x2FFE && strcmp(started_name, "virtio_kbd") == 0);
    /* Not at an address outside the image, not with a name that cannot be read, and not
     * for a task that runs a program of its own, or one that is gone. */
    assert(spawn_builtin(7, 1, USER_CODE_BASE + 0x3000, (uintptr_t)"x", 1) == 0);
    assert(spawn_builtin(7, 1, USER_CODE_BASE - 1, (uintptr_t)"x", 1) == 0);
    assert(spawn_builtin(7, 1, 0, (uintptr_t)"x", 1) == 0);
    valid_buffer = false;
    assert(spawn_builtin(7, 1, USER_CODE_BASE, (uintptr_t)"x", 1) == 0);
    valid_buffer = true;
    task.builtin_image = false;
    assert(spawn_builtin(7, 1, USER_CODE_BASE, (uintptr_t)"x", 1) == 0);
    task.builtin_image = true;
    assert(spawn_builtin(8, 1, USER_CODE_BASE, (uintptr_t)"x", 1) == 0);
    task.state = TASK_ZOMBIE;
    assert(spawn_builtin(7, 1, USER_CODE_BASE, (uintptr_t)"x", 1) == 0);
    assert(started == 1);
}

/* SYS_CONSOLE_READ: who may read the console log, into what memory, and what the caller
 * is told of where it got to. The log is the real one. */
static void test_console_read(void) {
    static char out[SYS_IO_MAX_BYTES + 2];
    uint64_t position;
    uintptr_t at = (uintptr_t)&position, to = (uintptr_t)(out + 1);
    reset();
    task_uid = 0;
    for (int i = 0; i < 300; i++) exo_console_log_put((char)('a' + i % 26));

    /* Root with the right to inspect tasks: the text, in several of the kernel's pieces,
     * and the position after it. Both of the caller's ranges were asked about, whole and
     * for writing. */
    position = 0;
    memset(out, '#', sizeof(out));
    assert(console_read(7, 1, INSPECT_CAP, at, to, 200) == 200 && position == 200);
    for (int i = 0; i < 200; i++) assert(out[1 + i] == (char)('a' + i % 26));
    assert(out[0] == '#' && out[201] == '#');
    assert(asked[1].addr == at && asked[1].len == sizeof(position) && asked[1].write);
    assert(asked[0].addr == to && asked[0].len == 200 && asked[0].write);
    /* From where it was, to the end; then nothing. */
    assert(console_read(7, 1, INSPECT_CAP, at, to, 200) == 100 && position == 300);
    assert(out[1] == (char)('a' + 200 % 26) && out[100] == (char)('a' + 299 % 26) && out[101] == 'a' + 100 % 26);
    assert(console_read(7, 1, INSPECT_CAP, at, to, 200) == 0 && position == 300);
    /* A position beyond the end comes back as the end. */
    position = UINT64_MAX;
    assert(console_read(7, 1, INSPECT_CAP, at, to, 1) == 0 && position == 300);
    /* The most that may be asked for, and one more. */
    position = 0;
    assert(console_read(7, 1, INSPECT_CAP, at, to, SYS_IO_MAX_BYTES) == 300 && position == 300);
    position = 0;
    assert(console_read(7, 1, INSPECT_CAP, at, to, SYS_IO_MAX_BYTES + 1) == -1 && position == 0);
    assert(console_read(7, 1, INSPECT_CAP, at, to, 0) == -1 && position == 0);

    /* Refused, and then nothing is written, neither text nor position: without the
     * capability, with one that is not the caller's, with one of another kind, with one
     * that lacks the right to read, and for anybody but root. */
    memset(out, '#', sizeof(out));
    assert(console_read(7, 1, EXO_INVALID_CAP, at, to, 200) == -1);
    assert(console_read(7, 1, OTHERS_INSPECT_CAP, at, to, 200) == -1);
    assert(console_read(7, 1, DEVICES_CAP, at, to, 200) == -1);
    assert(console_read(7, 1, WEAK_INSPECT_CAP, at, to, 200) == -1);
    task_uid = 1000;
    assert(console_read(7, 1, INSPECT_CAP, at, to, 200) == -1);
    task_uid = 0;
    identity_known = false;
    assert(console_read(7, 1, INSPECT_CAP, at, to, 200) == -1);
    identity_known = true;
    /* Memory the caller may not write: the position's, the text's, either. */
    refused_address = at;
    assert(console_read(7, 1, INSPECT_CAP, at, to, 200) == -1);
    refused_address = to;
    assert(console_read(7, 1, INSPECT_CAP, at, to, 200) == -1);
    refused_address = 0;
    memory_read_only = true;
    assert(console_read(7, 1, INSPECT_CAP, at, to, 200) == -1);
    memory_read_only = false;
    assert(position == 0 && out[1] == '#');
    assert(console_read(7, 1, INSPECT_CAP, at, to, 200) == 200 && position == 200);
}

int main(void) {
    test_console_read();
    test_irq_doorbell();
    test_machine_handed_to_init();
    test_spawn_name();
    reset();
    test_putting_a_task_together();
    test_print_user();
    reset();
    pin_ok = true;
    assert(disk_transfer_irq(7, 1, true, EXOFS_BASE_LBA, 2,
                            (uintptr_t)user_buffer) == 0);
    assert(task.state == TASK_BLOCK_IO && submitted && unpinned == 0);
    assert(submitted->data_done(submitted->context) && unpinned == 1);
    assert(task.io_in_flight);
    task.state = TASK_ZOMBIE;
    submitted->complete(submitted->context, BLOCK_OK);
    assert(!task.io_in_flight && !io_waiters[0].owner);

    reset();
    assert(disk_transfer_irq(7, 1, false, 0, 2, (uintptr_t)user_buffer) == 0);
    assert(staging_allocated && submitted->segment_count == 1);
    memset(staging, 0xA5, sizeof(user_buffer));
    submitted->complete(submitted->context, BLOCK_OK);
    assert(task.state == TASK_RUNNABLE && user_buffer[0] == 0 && staging_allocated);
    exo_syscall_io_resume(&task, &frame);
    assert(user_buffer[0] == 0xA5 && user_buffer[1023] == 0xA5 &&
           !staging_allocated && freed == 1);

    reset();
    assert(disk_transfer_irq(7, 1, false, 0, 2, (uintptr_t)user_buffer) == 0);
    submitted->complete(submitted->context, BLOCK_OK);
    task.state = TASK_ZOMBIE;
    exo_syscall_io_cleanup(7);
    assert(!staging_allocated && freed == 1 && user_buffer[0] == 0);

    reset();
    submit_status = BLOCK_ERR_AGAIN;
    assert(disk_transfer_irq(7, 1, false, 0, 2, (uintptr_t)user_buffer) == -1);
    assert(task.state == TASK_RUNNABLE && !task.io_in_flight &&
           !staging_allocated && freed == 1 && !io_waiters[0].owner);
    return 0;
}
