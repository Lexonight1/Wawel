/* Fuzz target for the syscall layer: any bytes at all as what a handful of tasks do.
 *
 * The kernel's own code runs, unchanged and whole: the capability table, the scheduler,
 * the console log, every file of ports/inbound/. What stands in for the
 * machine is below: memory, page tables as a list of mappings, two CPUs that take turns,
 * a clock that only counts, and a disk that is sectors in this program's memory and holds
 * what it is asked until it is told to answer. There is no device queue here.
 *
 * An input is a sequence of steps. A step is a syscall made by whichever task the
 * scheduler has put on a CPU, with a number and four arguments drawn from what a task
 * could know (what earlier calls returned, addresses it has mapped) and from what it
 * should not get away with (addresses just outside its memory, another task's
 * capability, a capability with one bit changed, any 64 bits); or an event: the timer's
 * tick, an interrupt line firing, the task faulting, bytes written into its own memory.
 * The first task starts as the kernel starts it, with the whole machine in its mailbox;
 * the others are what it spawns.
 *
 * What a run can find:
 *   memory safety of the kernel's code, by the sanitizers;
 *   a kernel access through a user address the task has not mapped, or a write to a
 *   page it may only read: user memory is mapped in this process at the kernel's own
 *   user addresses, each page with the task's rights, so such an access is a fault here;
 *   and the invariants checked after every step (check_invariants(), below) and after
 *   every input, when every task has been ended (check_nothing_left()). */
#define _GNU_SOURCE
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "../../core/cap/cap.c"
#include "../../core/sched/sched.c"
#include "../../core/console/console_log.c"
#include "../../core/block/block.c"
#include "../../core/smp/kernel_lock.c"
#include "../../kernel/console.c"
#include "../../ports/inbound/syscall.c"
#include "../../ports/inbound/syscall_ipc.c"
#include "../../ports/inbound/syscall_io.c"
#include "../../ports/inbound/syscall_notify.c"
#include "../../ports/inbound/syscall_sync.c"
#include "../../ports/inbound/syscall_block_async.c"
#include "../../ports/inbound/syscall_mem.c"
#include "../../ports/inbound/first_task.c"
#include "../../ports/inbound/trap_policy.c"
#include "test_frame_arch.h"
#include "../no_fpu.h"

/* A violated invariant ends the run like a sanitizer's report does, with the words. */
#define REQUIRE(condition, ...) \
    do { if (!(condition)) { fprintf(stderr, "\nINVARIANT: " __VA_ARGS__); fputc('\n', stderr); abort(); } } while (0)

/* ---- Memory. Physical memory is one file in memory, mapped where the kernel reaches it
 * (arch_phys_ptr() is the identity on a PC, so a frame's physical address is its address
 * here). A task's pages are the same file's pages mapped a second time, at the task's
 * user addresses, for whichever address space the acting CPU has loaded. */
#define RAM_BASE   0x10000000ULL
#define RAM_FRAMES 768U
#define USER_LOW   0x40000000ULL  /* the part of the user address range this process keeps */
#define USER_HIGH  0x78000000ULL  /* free for it: every address of the shared map (exo_config.h)
                                   * is below it, and the address sanitizer's own memory begins
                                   * just under 0x80000000 */
_Static_assert(USER_LOW == USER_CODE_BASE && USER_HIGH <= ARCH_USER_VADDR_MAX && USER_VGA_MMIO_VADDR + 16 * PAGE_SIZE <= USER_HIGH,
               "the user map moved");

static int ram_file = -1;
static uint8_t frame_taken[RAM_FRAMES], frame_dirty[RAM_FRAMES];
static unsigned frames_out;

static bool in_ram(uint64_t phys) {
    return phys >= RAM_BASE && phys < RAM_BASE + (uint64_t)RAM_FRAMES * PAGE_SIZE && phys % PAGE_SIZE == 0;
}

struct mapping { uint64_t vaddr, phys, flags; };
#define SPACES      24
#define SPACE_PAGES 128
static struct space { uint64_t root; unsigned count; struct mapping page[SPACE_PAGES]; } spaces[SPACES];
static uint64_t shown_root; /* the address space whose pages are mapped at the user addresses now */

static struct space *space_of(uint64_t root) {
    for (int i = 0; root && i < SPACES; i++)
        if (spaces[i].root == root) return &spaces[i];
    return 0;
}

static struct mapping *mapping_of(struct space *space, uint64_t vaddr) {
    for (unsigned i = 0; space && i < space->count; i++)
        if (space->page[i].vaddr == (vaddr & ~0xFFFULL)) return &space->page[i];
    return 0;
}

static void host_unmap(uint64_t vaddr, uint64_t length) {
    void *at = mmap((void *)(uintptr_t)vaddr, length, PROT_NONE,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0);
    assert(at == (void *)(uintptr_t)vaddr);
}

static void host_map(const struct mapping *page) {
    int rights = PROT_READ | (page->flags & MMU_MAP_WRITE ? PROT_WRITE : 0);
    void *at;
    /* A frame, or memory that is not RAM (a device's registers, the built-in image):
     * of the latter a task sees a page of zeros here. */
    if (in_ram(page->phys))
        at = mmap((void *)(uintptr_t)page->vaddr, PAGE_SIZE, rights, MAP_SHARED | MAP_FIXED, ram_file,
                  (off_t)(page->phys - RAM_BASE));
    else
        at = mmap((void *)(uintptr_t)page->vaddr, PAGE_SIZE, rights, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    assert(at == (void *)(uintptr_t)page->vaddr);
}

static void show(uint64_t root) {
    if (shown_root == root) return;
    host_unmap(USER_LOW, USER_HIGH - USER_LOW);
    struct space *space = space_of(root);
    for (unsigned i = 0; space && i < space->count; i++) host_map(&space->page[i]);
    shown_root = root;
}

uint64_t pmm_alloc_frame(void) {
    for (unsigned i = 0; i < RAM_FRAMES; i++) {
        if (frame_taken[i]) continue;
        frame_taken[i] = frame_dirty[i] = 1;
        frames_out++;
        return RAM_BASE + (uint64_t)i * PAGE_SIZE;
    }
    return 0;
}

uint64_t pmm_alloc_contiguous(size_t count) {
    for (unsigned first = 0; count && first + count <= RAM_FRAMES; first++) {
        unsigned run = 0;
        while (run < count && !frame_taken[first + run]) run++;
        if (run < count) continue;
        for (unsigned i = first; i < first + count; i++) frame_taken[i] = frame_dirty[i] = 1;
        frames_out += (unsigned)count;
        return RAM_BASE + (uint64_t)first * PAGE_SIZE;
    }
    return 0;
}

void pmm_free_frame(uint64_t phys) {
    REQUIRE(in_ram(phys), "the kernel freed %#llx, which is no frame", (unsigned long long)phys);
    unsigned index = (unsigned)((phys - RAM_BASE) / PAGE_SIZE);
    REQUIRE(frame_taken[index], "the kernel freed frame %#llx twice", (unsigned long long)phys);
    /* A frame that goes back while a task still has it mapped is that task's window on
     * whoever is given the frame next. */
    for (int i = 0; i < SPACES; i++)
        for (unsigned j = 0; spaces[i].root && j < spaces[i].count; j++)
            REQUIRE(spaces[i].page[j].phys != phys, "frame %#llx was freed while mapped at %#llx",
                    (unsigned long long)phys, (unsigned long long)spaces[i].page[j].vaddr);
    for (int i = 0; i < SPACES; i++)
        REQUIRE(spaces[i].root != phys, "the root of a live address space was freed");
    frame_taken[index] = 0;
    frames_out--;
}

uint64_t pmm_free_frames(void) { return RAM_FRAMES - frames_out; }

/* ---- The CPUs. One acts at a time; the others are where they last left the kernel. */
#define CPUS 2U
static uint32_t acting;
static uint64_t cpu_space[CPUS], cpu_frame[CPUS]; /* a frame of 0: the CPU is idle */
static bool cpu_called[CPUS];
static uint64_t kernel_root;

uint32_t arch_cpu_id(void) { return acting; }
uint32_t arch_cpu_count(void) { return CPUS; }
void arch_send_ipi(uint32_t cpu, enum exo_ipi kind) { if (cpu < CPUS && kind == EXO_IPI_RESCHEDULE) cpu_called[cpu] = true; }
uint64_t arch_cpu_idle_stack_top(void) { return 0; }
void arch_enter_idle(uint64_t stack_top) { (void)stack_top; abort(); }
void arch_enter_user_context(uint64_t frame) { (void)frame; abort(); }
void arch_cpu_pause(void) {}
static uint64_t interrupts_off;
uint64_t arch_irq_save(void) { return ++interrupts_off; }
void arch_irq_restore(uint64_t flags) { assert(flags == interrupts_off--); }
void arch_tick_set(bool enabled) { (void)enabled; }
void arch_set_kernel_stack(uint64_t top) { (void)top; }
static uint64_t clock_us;
uint64_t arch_clock_us(void) { return clock_us += 100; }
void arch_console_putc(char c) { (void)c; }
static uint64_t random_count;
uint64_t exo_get_random64(void) { return 0x9E3779B97F4A7C15ULL * ++random_count; }

uint64_t arch_init_user_context(uint64_t kstack_top, uint64_t entry, uint64_t stack_top) {
    (void)entry; (void)stack_top;
    struct trapframe *frame = (struct trapframe *)(uintptr_t)(kstack_top - 2 * sizeof(struct trapframe));
    memset(frame, 0, sizeof(*frame));
    return (uint64_t)(uintptr_t)frame;
}

uint64_t mmu_current_space(void) { return cpu_space[acting]; }
void mmu_switch_space(uint64_t root) { cpu_space[acting] = root; show(root); }

uint64_t mmu_create_address_space(uint64_t kernel) {
    (void)kernel;
    for (int i = 0; i < SPACES; i++) {
        if (spaces[i].root) continue;
        uint64_t root = pmm_alloc_frame();
        if (!root) return 0;
        spaces[i].root = root;
        spaces[i].count = 0;
        return root;
    }
    return 0;
}

void mmu_destroy_address_space(uint64_t root, uint64_t kernel) {
    (void)kernel;
    struct space *space = space_of(root);
    REQUIRE(space && root != kernel_root, "the kernel destroyed an address space that is none");
    for (uint32_t cpu = 0; cpu < CPUS; cpu++)
        REQUIRE(cpu_space[cpu] != root, "an address space was destroyed while a CPU had it loaded");
    space->root = 0;
    space->count = 0;
    pmm_free_frame(root);
}

bool mmu_map_page(uint64_t root, uint64_t vaddr, uint64_t phys, uint64_t flags) {
    struct space *space = space_of(root);
    /* Only the part of the user range this process keeps free can be mapped here; the
     * rest is refused as a page table that could not be made. */
    if (!space || vaddr % PAGE_SIZE || vaddr < USER_LOW || vaddr >= USER_HIGH) return false;
    if (mapping_of(space, vaddr) || space->count == SPACE_PAGES) return false; /* as the page tables refuse it */
    struct mapping *page = &space->page[space->count++];
    *page = (struct mapping){vaddr, phys, flags};
    if (shown_root == root) host_map(page);
    return true;
}

void mmu_unmap_page(uint64_t root, uint64_t vaddr) {
    struct space *space = space_of(root);
    struct mapping *page = mapping_of(space, vaddr);
    if (!page) return;
    *page = space->page[--space->count];
    if (shown_root == root) host_unmap(vaddr & ~0xFFFULL, PAGE_SIZE);
}

uint64_t mmu_virt_to_phys(uint64_t root, uint64_t vaddr) {
    struct mapping *page = mapping_of(space_of(root), vaddr);
    return page ? page->phys + (vaddr & 0xFFF) : 0;
}

bool mmu_check_user_page(uint64_t root, uint64_t vaddr, bool write) {
    struct mapping *page = mapping_of(space_of(root), vaddr);
    return page && (page->flags & MMU_MAP_USER) && (!write || (page->flags & MMU_MAP_WRITE));
}

/* ---- The machine's devices: a keyboard on a line, text cells, a serial port. */
bool arch_device_next(unsigned *cursor, struct exo_device *out) {
    static const struct exo_device list[] = {
        {EXO_DEVICE_PS2_KEYBOARD, 1, 0}, {EXO_DEVICE_VGA_TEXT, 0, 0xB8000}, {EXO_DEVICE_SERIAL_16550, 10, 0x9000000}};
    if (*cursor >= sizeof(list) / sizeof(list[0])) return false;
    *out = list[(*cursor)++];
    return true;
}
bool arch_irq_line_open(uint32_t line) { (void)line; return true; }
void arch_devices_task_exit(exo_task_t task) { (void)task; }
bool arch_dispatch_machine_syscall(exo_task_t caller, uint64_t number, struct trapframe *tf) {
    (void)caller; (void)number; (void)tf;
    return false;
}
bool arch_boot_identity_present(const struct boot_info *info) { (void)info; return false; }
enum boot_disk_verdict arch_boot_disk_check(const struct boot_info *info, const struct boot_disk *disk) {
    (void)info; (void)disk;
    return (enum boot_disk_verdict)0;
}

/* ---- The disk: sectors in this program's memory. Asked in turn, it answers at once.
 * Asked through its queue, once interrupts are on, it holds each request until an event
 * has it answer the oldest: in order, or with an error. It never answers from inside
 * the call that asks, which is what the kernel is promised of any disk. */
#define DISK_SECTORS (EXOFS_DATA_LBA + 64U) /* it ends in the filesystem's second area */
static uint8_t disk_bytes[DISK_SECTORS * SECTOR_SIZE];
static bool disk_written = true; /* since it was filled, which takes longer than most inputs */
static struct block_irq_req *disk_held[BLOCK_IRQ_QUEUE_SLOTS];
static unsigned disk_held_count;

/* The kernel's promise for every disk: nothing is written outside the filesystem. */
static void disk_write_allowed(uint64_t lba, uint64_t sectors) {
    disk_written = true;
    REQUIRE((lba >= EXOFS_BASE_LBA && lba + sectors <= EXOFS_END_LBA) ||
            (lba >= EXOFS_DATA_LBA && lba + sectors <= EXOFS_DATA_END_LBA),
            "the disk was told to write sectors %llu to %llu, outside the filesystem",
            (unsigned long long)lba, (unsigned long long)(lba + sectors - 1));
}

static int disk_sync_io(void *ctx, uint64_t lba, uint32_t count, uint64_t phys, bool write) {
    (void)ctx;
    if (write) disk_write_allowed(lba, count);
    uint8_t *sectors = disk_bytes + lba * SECTOR_SIZE, *memory = (uint8_t *)(uintptr_t)phys;
    if (write) memcpy(sectors, memory, (size_t)count * SECTOR_SIZE);
    else memcpy(memory, sectors, (size_t)count * SECTOR_SIZE);
    return BLOCK_OK;
}
static bool disk_enable_irq(void *ctx) { (void)ctx; return true; }
static int disk_submit_irq(void *ctx, struct block_irq_req *request) {
    (void)ctx;
    if (disk_held_count == BLOCK_IRQ_QUEUE_SLOTS) return BLOCK_ERR_AGAIN;
    disk_held[disk_held_count++] = request;
    return BLOCK_OK;
}
static void disk_irq_tick(void *ctx) { (void)ctx; }
static bool disk_irq_busy(void *ctx) { (void)ctx; return disk_held_count != 0; }
static const struct block_ops disk_ops = {"fuzz-disk", DISK_SECTORS, disk_sync_io, 0, disk_enable_irq,
                                          disk_submit_irq, disk_irq_tick, disk_irq_busy};

/* The disk answers its oldest request, as its interrupt handler would in the kernel. */
static void disk_answers(bool in_order) {
    if (!disk_held_count) return;
    struct block_irq_req *request = disk_held[0];
    memmove(disk_held, disk_held + 1, --disk_held_count * sizeof(disk_held[0]));
    int status = in_order ? BLOCK_OK : BLOCK_ERR_IO;
    if (request->is_write) disk_write_allowed(request->lba, request->sector_count);
    uint8_t *sectors = disk_bytes + request->lba * SECTOR_SIZE;
    for (uint32_t i = 0; in_order && i < request->segment_count; i++) {
        uint8_t *memory = (uint8_t *)(uintptr_t)request->segments[i].phys_addr;
        REQUIRE(sectors + request->segments[i].length <= disk_bytes + sizeof(disk_bytes),
                "the disk was asked for sectors beyond its end");
        if (request->is_write) memcpy(sectors, memory, request->segments[i].length);
        else memcpy(memory, sectors, request->segments[i].length);
        sectors += request->segments[i].length;
    }
    if (in_order && request->is_write && request->data_done && !request->data_done(request->context)) status = BLOCK_ERR_IO;
    request->complete(request->context, status);
}

/* The built-in image: one page, which no task here ever runs. */
__asm__(".pushsection .data\n.balign 4096\n.globl _user_phys_start\n_user_phys_start:\n.zero 4096\n"
        ".globl _user_phys_end\n_user_phys_end:\n.popsection\n");
extern uint8_t _user_phys_start[];

/* ---- Entering the kernel, as a trap handler does. */
static void kernel_enter(uint32_t cpu) {
    acting = cpu;
    show(cpu_space[cpu]);
    exo_kernel_enter();
}

static void kernel_leave(uint64_t frame) {
    cpu_frame[acting] = frame;
    exo_kernel_leave();
    REQUIRE(interrupts_off == 0 && !exo_kernel_lock_word.locked, "the kernel was left with its lock held");
}

/* A CPU that another CPU called does what the call asks before anything else. */
static void answer_call(uint32_t cpu) {
    if (!cpu_called[cpu]) return;
    cpu_called[cpu] = false;
    kernel_enter(cpu);
    kernel_leave(sched_reschedule(cpu_frame[cpu]));
}

/* ---- What is checked after every step. */
static unsigned count_caps(enum cap_type type) {
    unsigned count = 0;
    for (int i = 0; i < EXO_MAX_CAPS; i++) count += cap_table[i].type == (uint16_t)type;
    return count;
}

static exo_task_t was_root_mask_tasks[MAX_TASKS];
static bool was_not_root[MAX_TASKS];

static void check_invariants(void) {
    /* Capabilities and room: every capability a task is counted for and every bit of
     * room add up to what there was to give, for as long as the first task is there to
     * be the last heir; after it, room may be gone and none may appear. */
    unsigned counted = 0, room = unassigned_room, slices = 0;
    for (int i = 0; i < EXO_MAX_CAPS; i++) {
        const struct exo_cap *cap = &cap_table[i];
        if (cap->type == CAP_NONE) continue;
        counted += payer(cap) != 0;
        slices += cap->type == CAP_TIME_SLICE;
        if (cap->owner) {
            int slot = sched_get_task_slot(cap->owner);
            bool there = slot >= 0;
            for (int j = 0; !there && j < MAX_TASKS; j++)   /* ended, and not yet cleared away */
                there = tasks[j].state == TASK_ZOMBIE && tasks[j].id == cap->owner;
            REQUIRE(there, "capability slot %d is owned by task %u, which does not exist", i, cap->owner);
        }
        if (cap->bound_space && cap->owner && (cap->type == CAP_FRAME || cap->type == CAP_MMIO)) {
            int slot = sched_get_task_slot(cap->owner);
            REQUIRE(slot < 0 || tasks[slot].space == cap->bound_space,
                    "capability slot %d is task %u's and mapped in another task", i, cap->owner);
        }
        if (cap->type == CAP_FRAME && in_ram(cap->resource))
            REQUIRE(frame_taken[(cap->resource - RAM_BASE) / PAGE_SIZE],
                    "capability slot %d names frame %#llx, which is free", i, (unsigned long long)cap->resource);
    }
    for (int i = 0; i < EXO_CAP_ACCOUNTS; i++) room += accounts[i].task ? accounts[i].room : 0;
    unsigned all = EXO_MAX_CAPS - EXO_KERNEL_CAPS;
    REQUIRE(counted + room <= all, "%u capabilities counted and %u of room: more than the %u there are", counted, room, all);
    if (sched_get_task(1))
        REQUIRE(counted + room == all, "%u capabilities counted and %u of room: not the %u there are", counted, room, all);

    /* Time: there are 32 slices, and a slice is held through one capability. The
     * capability table is the truth of it; the scheduler's own list is a note it makes
     * again when it next looks, so it is not what is checked here. */
    bool slice_held[EXO_TIME_SLICES] = {false};
    for (int i = 0; i < EXO_MAX_CAPS; i++) {
        if (cap_table[i].type != CAP_TIME_SLICE) continue;
        uint64_t slice = cap_table[i].resource;
        REQUIRE(slice < EXO_TIME_SLICES && !slice_held[slice], "time slice %llu is held twice, or is none",
                (unsigned long long)slice);
        slice_held[slice] = true;
    }
    REQUIRE(slices <= EXO_TIME_SLICES, "%u time slices are held", slices);

    /* What cannot be copied exists as often as the kernel made it. */
    REQUIRE(count_caps(CAP_DEVICES) <= 1 && count_caps(CAP_TIME_POOL) <= 1 && count_caps(CAP_INSPECT) <= 2,
            "a right to the machine's devices, to its time or to inspect tasks was made or copied");

    /* A mailbox: of what a task did not ask for, one from a sender, and one slot stays
     * free; its spawner and the kernel are held to neither. Of a task that runs: one
     * that has ended keeps its mailbox until it is cleared away, and whose child it
     * was is no longer said of it. */
    for (int slot = 0; slot < MAX_TASKS; slot++) {
        if (tasks[slot].state == TASK_UNUSED || tasks[slot].state == TASK_ZOMBIE) continue;
        unsigned unasked = 0;
        for (int i = 0; i < MAILBOX_SLOTS; i++) {
            const struct mailbox_entry *entry = &task_mailbox[slot][i];
            if (entry->cap == EXO_INVALID_CAP || entry->reply || !entry->sender || entry->sender == tasks[slot].parent) continue;
            unasked++;
            for (int j = 0; j < i; j++)
                REQUIRE(task_mailbox[slot][j].cap == EXO_INVALID_CAP || task_mailbox[slot][j].reply ||
                        task_mailbox[slot][j].sender != entry->sender,
                        "task %u has two messages from task %u in its mailbox", tasks[slot].id, entry->sender);
        }
        REQUIRE(unasked < MAILBOX_SLOTS, "task %u's mailbox is full of what it did not ask for", tasks[slot].id);
    }

    /* Who a task is: one that is not root does not become root. */
    for (int slot = 0; slot < MAX_TASKS; slot++) {
        if (tasks[slot].state == TASK_UNUSED || tasks[slot].state == TASK_ZOMBIE) {
            was_root_mask_tasks[slot] = 0;
            continue;
        }
        if (was_root_mask_tasks[slot] != tasks[slot].id) {
            was_root_mask_tasks[slot] = tasks[slot].id;
            was_not_root[slot] = false;
        }
        REQUIRE(!(was_not_root[slot] && tasks[slot].uid == 0), "task %u was not root and is root now", tasks[slot].id);
        if (tasks[slot].uid != 0) was_not_root[slot] = true;
    }

    /* What a CPU runs is what the scheduler says it runs. */
    for (uint32_t cpu = 0; cpu < CPUS; cpu++) {
        if (current_idx[cpu] < 0) {
            REQUIRE(cpu_frame[cpu] == 0, "CPU %u runs a task the scheduler does not know of", cpu);
        } else {
            const struct task *task = &tasks[current_idx[cpu]];
            /* A task ended from another CPU is still this CPU's until the call that
             * tells it so has been answered. */
            bool ended_elsewhere = task->state == TASK_ZOMBIE && cpu_called[cpu];
            REQUIRE(cpu_frame[cpu] != 0 && task->running_cpu == cpu && (task->state == TASK_RUNNABLE || ended_elsewhere),
                    "CPU %u was given task %u, which cannot run there (state %u, on CPU %u, frame %#llx)", cpu,
                    task->id, (unsigned)task->state, task->running_cpu, (unsigned long long)cpu_frame[cpu]);
        }
    }
}

/* ---- One input. */
static const uint8_t *input;
static size_t input_left;

static uint8_t take(void) {
    if (!input_left) return 0;
    input_left--;
    return *input++;
}

static uint64_t take64(void) {
    uint64_t value = 0;
    for (int i = 0; i < 8; i++) value |= (uint64_t)take() << (8 * i);
    return value;
}

#define RECENT 32
static uint64_t recent[RECENT];
static unsigned recent_count;

static void remember(uint64_t value) {
    if (value == 0 || value == UINT64_MAX) return;
    recent[recent_count++ % RECENT] = value;
}

/* Addresses: some a task has, or could map; some it must be refused. */
static const uint64_t addresses[] = {
    USER_STACK_VADDR, USER_STACK_VADDR + PAGE_SIZE - 256, USER_STACK_VADDR + PAGE_SIZE, USER_STACK_VADDR - 8,
    USER_SCRATCH_VADDR, USER_SCRATCH_VADDR + PAGE_SIZE - 256, USER_SCRATCH_VADDR + PAGE_SIZE,
    USER_SCRATCH_VADDR + 8 * PAGE_SIZE, USER_CODE_BASE, USER_CONSOLE_RING_VADDR, USER_VGA_MMIO_VADDR,
    USER_LOW - 8, USER_HIGH - PAGE_SIZE, USER_HIGH - 8, USER_HIGH, 0, 8, RAM_BASE, RAM_BASE + PAGE_SIZE,
    ARCH_USER_VADDR_MAX - PAGE_SIZE, ARCH_USER_VADDR_MAX, UINT64_MAX - PAGE_SIZE + 1, UINT64_MAX,
};
static const uint64_t lengths[] = {0, 1, 8, 15, 16, 36, 512, 513, PAGE_SIZE, PAGE_SIZE + 1, 32768, 32769, 1ULL << 32, UINT64_MAX,
    EXOFS_END_LBA - 1, EXOFS_END_LBA, EXOFS_DATA_LBA - 1, EXOFS_DATA_LBA, DISK_SECTORS}; /* and the disk's edges */
enum { EDGE_TABLES_LAST = 14, EDGE_TABLES_END, EDGE_BEFORE_DATA, EDGE_DATA, EDGE_DISK_END };

static uint8_t *own_memory(uint32_t cpu, uint64_t vaddr, bool to_write);

static uint64_t argument(uint32_t cpu) {
    uint8_t kind = take(), which = take();
    switch (kind % 10) {
    case 0: return which;
    case 1: return recent[which % RECENT];
    case 2: return recent[which % RECENT] ^ (1ULL << (take() % 64));
    case 3: return addresses[which % (sizeof(addresses) / sizeof(addresses[0]))] + take(); /* to the byte: a page's end */
    case 4: return tasks[which % MAX_TASKS].state != TASK_UNUSED ? tasks[which % MAX_TASKS].id : which % 20;
    case 5: return which & 0x3F;
    case 6: return take64() ^ which;
    case 7: return lengths[which % (sizeof(lengths) / sizeof(lengths[0]))];
    case 8: { /* what the task finds in its own memory, where the kernel wrote it: eight
               * bytes at an address it has mapped (a reply capability in a message, a
               * capability in a listing) */
        uint64_t vaddr = addresses[which % 8] + take() * 8ULL, value = 0;
        for (int i = 0; i < 8; i++) {
            const uint8_t *at = own_memory(cpu, vaddr + (uint64_t)i, false);
            value |= (uint64_t)(at ? *at : 0) << (8 * i);
        }
        return value;
    }
    default: return UINT64_MAX - which; /* -1 and its neighbours: "any", "none", an error passed on */
    }
}

/* Where the task a CPU runs has `vaddr` in its own memory, to read or to write there as
 * its own code would: null unless it has the page mapped, as its own, for that. */
static uint8_t *own_memory(uint32_t cpu, uint64_t vaddr, bool to_write) {
    if (current_idx[cpu] < 0) return 0;
    struct mapping *page = mapping_of(space_of(tasks[current_idx[cpu]].space), vaddr);
    if (!page || !(page->flags & MMU_MAP_USER) || (to_write && !(page->flags & MMU_MAP_WRITE)) || !in_ram(page->phys))
        return 0;
    return (uint8_t *)(uintptr_t)(page->phys + (vaddr & 0xFFF));
}

/* With FUZZ_SAY in the environment, each step of an input is said: for reading what one
 * input does, a seed or one that ended a run. */
static bool say;

/* Whether task `id` is one that `caller` is still putting together, before a call that is
 * for such a task alone. */
static bool being_made_by(exo_task_t caller, uint64_t id) {
    for (int slot = 0; slot < MAX_TASKS; slot++)
        if (tasks[slot].state == TASK_LOADING && tasks[slot].id == (exo_task_t)id) return tasks[slot].parent == caller;
    return false;
}

/* What a call that puts a task together did, against what it may do. */
static void check_task_call(exo_task_t caller, uint64_t uid, uint64_t number, const uint64_t *args,
                            bool its_own, uint64_t result) {
    if (number == SYS_TASK_CREATE && result) {
        const struct task *made = sched_get_task((exo_task_t)result);
        REQUIRE(made && made->parent == caller && made->state == TASK_LOADING, "task %u made a task that is not its to fill", caller);
        REQUIRE(made->uid == (args[2] == EXO_OWN_IDENTITY ? uid : args[2]) && (uid == 0 || made->uid == uid),
                "task %u, of user %llu, made a task of user %llu", caller, (unsigned long long)uid, (unsigned long long)made->uid);
    }
    if ((number == SYS_TASK_MAP || number == SYS_TASK_START || number == SYS_TASK_DROP) && result == 0)
        REQUIRE(its_own, "task %u changed task %u, which it is not putting together", caller, (exo_task_t)args[0]);
    if (number == SYS_TASK_MAP && result == 0) {
        const struct exo_cap *page = exo_cap_lookup((exo_task_t)args[0], args[1], 0);
        REQUIRE(page && page->rights == args[3] && args[2] >= USER_CODE_BASE && args[2] < ARCH_USER_VADDR_MAX,
                "a page was put into task %u that is not its own, or has other rights", (exo_task_t)args[0]);
    }
}

/* The numbers tried: every syscall there is, and some beyond the last. */
#define NUMBERS 80
_Static_assert(SYS_TASK_DROP < NUMBERS, "the fuzzer does not reach the last syscall");

static void syscall_step(void) {
    uint8_t who = take(), pick = take();
    uint32_t cpu = who % CPUS;
    uint64_t number = pick < 240 ? pick % NUMBERS : take64();
    /* Mostly a CPU answers another CPU's call before its task gets to make a syscall;
     * sometimes the syscall comes first, as it does when the task was already on its
     * way into the kernel. */
    if (who < 224) answer_call(cpu);
    struct trapframe *frame = (struct trapframe *)(uintptr_t)cpu_frame[cpu];
    if (frame) remember(test_syscall_result(frame)); /* what the task's last call returned */
    uint64_t args[4];
    for (int i = 0; i < 4; i++) args[i] = argument(cpu);
    if (!frame) return; /* the CPU is idle: nobody is there to make the call */
    *frame = test_syscall_frame(number, args[0], args[1], args[2], args[3]);
    exo_task_t caller = tasks[current_idx[cpu]].id;
    uint64_t uid = tasks[current_idx[cpu]].uid;
    bool its_own = being_made_by(caller, args[0]);
    kernel_enter(cpu);
    uint64_t next = exo_syscall_enter(frame);
    kernel_leave(next);
    if (say)
        fprintf(stderr, "cpu %u task %u: syscall %llu(%#llx, %#llx, %#llx, %#llx) -> %s%#llx\n", cpu, caller,
                (unsigned long long)number, (unsigned long long)args[0], (unsigned long long)args[1],
                (unsigned long long)args[2], (unsigned long long)args[3],
                next == (uint64_t)(uintptr_t)frame ? "" : "(another task runs) ",
                (unsigned long long)test_syscall_result(frame));
    if (next == (uint64_t)(uintptr_t)frame) check_task_call(caller, uid, number, args, its_own, test_syscall_result(frame));
}

static void event_step(void) {
    uint8_t kind = take();
    uint32_t cpu = take() % CPUS;
    if (say) fprintf(stderr, "event %u on cpu %u\n", kind % 7, cpu);
    switch (kind % 7) {
    case 0: /* the timer, which interrupts the first CPU */
        kernel_enter(0);
        kernel_leave(exo_timer_tick(cpu_frame[0]));
        break;
    case 1:
        answer_call(cpu);
        break;
    case 2: { /* a device's interrupt line */
        static const uint32_t lines[] = {1, 10, 5, 0, EXO_IRQ_LINES - 1, EXO_IRQ_LINES, UINT32_MAX};
        kernel_enter(0);
        exo_irq_notify(lines[take() % (sizeof(lines) / sizeof(lines[0]))]);
        kernel_leave(sched_resume_after_irq(cpu_frame[0]));
        break;
    }
    case 3: { /* the task a CPU runs faults */
        if (!cpu_frame[cpu]) break;
        const struct exo_fault fault = {.number = 14, .name = "page fault", .address = 0x1000, .has_address = true};
        kernel_enter(cpu);
        kernel_leave(exo_user_fault((struct trapframe *)(uintptr_t)cpu_frame[cpu], &fault));
        break;
    }
    case 5: /* the disk answers its oldest request, in order mostly */
        kernel_enter(0);
        disk_answers(cpu == 0 || take() % 4 != 0);
        kernel_leave(sched_resume_after_irq(cpu_frame[0]));
        break;
    case 6: /* the boot disk goes over to interrupts, as it does once at boot */
        kernel_enter(0);
        block_enable_irq();
        kernel_leave(cpu_frame[0]);
        break;
    default: { /* the task writes into its own memory */
        uint64_t vaddr = addresses[take() % 8] + take();
        size_t length = take() % 64;
        for (size_t i = 0; i < length; i++) {
            uint8_t byte = take(), *at = own_memory(cpu, vaddr + i, true);
            if (at) *at = byte;
        }
        break;
    }
    }
}

/* ---- Before an input: everything as the kernel finds it at boot. */
static unsigned frames_at_boot;

static void reset(void) {
    for (unsigned i = 0; i < RAM_FRAMES; i++) {
        if (frame_dirty[i]) memset((void *)(uintptr_t)(RAM_BASE + (uint64_t)i * PAGE_SIZE), 0, PAGE_SIZE);
        frame_taken[i] = frame_dirty[i] = 0;
    }
    frames_out = 0;
    shown_root = 0;
    host_unmap(USER_LOW, USER_HIGH - USER_LOW);
    memset(spaces, 0, sizeof(spaces));
    memset(cpu_space, 0, sizeof(cpu_space));
    memset(cpu_frame, 0, sizeof(cpu_frame));
    memset(cpu_called, 0, sizeof(cpu_called));
    acting = 0;
    clock_us = random_count = interrupts_off = 0;
    memset(recent, 0, sizeof(recent));
    recent_count = 0;
    memset(was_root_mask_tasks, 0, sizeof(was_root_mask_tasks));
    memset(was_not_root, 0, sizeof(was_not_root));

    /* The kernel's own state, file by file: what its boot code sets, and what it leaves
     * as the image has it. */
    memset(&exo_kernel_lock_word, 0, sizeof(exo_kernel_lock_word));
    memset(tasks, 0, sizeof(tasks));
    memset(round, 0, sizeof(round));
    memset(round_place, 0, sizeof(round_place));
    memset(last_slice, 0, sizeof(last_slice));
    memset(turn_began, 0, sizeof(turn_began));
    round_length = 0;
    slices_seen = 0;
    tick_number = 0;
    first_task = 0;
    all_done_reported = false;
    memset(slots, 0, sizeof(slots));
    claimed = 0;
    memset(current_tasks, 0, sizeof(current_tasks));
    memset(task_mailbox, 0, sizeof(task_mailbox));
    memset(io_waiters, 0, sizeof(io_waiters));
    memset(irq_bells, 0, sizeof(irq_bells));
    memset((void *)irq_pending, 0, sizeof(irq_pending));
    memset(&disk_buffer_lock, 0, sizeof(disk_buffer_lock));
    disk_buffer_phys = 0;
    memset(bindings, 0, sizeof(bindings));
    memset(requests, 0, sizeof(requests));

    for (size_t i = 0; disk_written && i < sizeof(disk_bytes); i++) disk_bytes[i] = (uint8_t)(i / SECTOR_SIZE + i);
    disk_written = false;
    disk_held_count = 0;
    assert(block_register_device(&disk_ops, 0));

    kernel_root = pmm_alloc_frame();
    spaces[0].root = kernel_root;
    for (uint32_t cpu = 0; cpu < CPUS; cpu++) cpu_space[cpu] = kernel_root;
    assert(exo_syscall_io_init());
    frames_at_boot = frames_out;
    exo_cap_init();
    sched_init(kernel_root);
    const char *failed = exo_first_task_start((void (*)(void))(uintptr_t)_user_phys_start, 1);
    assert(!failed);
    scheduler_started = true;
    for (uint32_t cpu = 0; cpu < CPUS; cpu++) {
        kernel_enter(cpu);
        kernel_leave(sched_schedule(0));
    }
}

/* ---- After an input: every task is ended, and nothing of any of them may be left. */

static void check_nothing_left(void) {
    for (int round_of = 0; round_of < 3; round_of++) {
        kernel_enter(0);
        for (int slot = 0; slot < MAX_TASKS; slot++)
            if (tasks[slot].state != TASK_UNUSED && tasks[slot].state != TASK_ZOMBIE) kill_slot(slot);
        /* What a task that is gone still had with the disk is the disk's until it
         * answers: only then are the task and its memory cleared away. */
        while (disk_held_count) disk_answers(true);
        kernel_leave(sched_schedule(cpu_frame[0]));
        for (uint32_t cpu = 0; cpu < CPUS; cpu++) {
            kernel_enter(cpu);
            kernel_leave(sched_schedule(cpu_frame[cpu]));
        }
    }
    for (int slot = 0; slot < MAX_TASKS; slot++)
        REQUIRE(tasks[slot].state == TASK_UNUSED, "task %u was ended and is still there", tasks[slot].id);
    for (int i = 0; i < EXO_MAX_CAPS; i++)
        REQUIRE(cap_table[i].type == CAP_NONE || cap_table[i].owner == 0,
                "with every task gone, capability slot %d (type %u) is still task %u's", i, cap_table[i].type, cap_table[i].owner);
    unsigned kept = 0; /* frames behind capabilities the kernel itself still holds */
    for (int i = 0; i < EXO_MAX_CAPS; i++) kept += cap_table[i].type == CAP_FRAME;
    REQUIRE(frames_out <= frames_at_boot + kept,
            "with every task gone, %u frames are in use where %u were at boot", frames_out, frames_at_boot);
    for (int i = 1; i < SPACES; i++) REQUIRE(!spaces[i].root, "with every task gone, an address space is left");
    for (int i = 0; i < EXO_CAP_ACCOUNTS; i++) REQUIRE(!accounts[i].task, "with every task gone, task %u has an account", accounts[i].task);
}

int LLVMFuzzerInitialize(int *argc, char ***argv) {
    (void)argc; (void)argv;
    say = getenv("FUZZ_SAY") != 0;
    ram_file = memfd_create("ram", 0);
    assert(ram_file >= 0 && ftruncate(ram_file, (off_t)RAM_FRAMES * PAGE_SIZE) == 0);
    void *ram = mmap((void *)(uintptr_t)RAM_BASE, (size_t)RAM_FRAMES * PAGE_SIZE, PROT_READ | PROT_WRITE,
                     MAP_SHARED | MAP_FIXED_NOREPLACE, ram_file, 0);
    void *user = mmap((void *)(uintptr_t)USER_LOW, USER_HIGH - USER_LOW, PROT_NONE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE | MAP_NORESERVE, -1, 0);
    if (ram != (void *)(uintptr_t)RAM_BASE || user != (void *)(uintptr_t)USER_LOW) {
        fprintf(stderr, "this process has something where the kernel's memory or its tasks' is to be mapped\n");
        abort();
    }
    return 0;
}

#define STEPS_MAX 64

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    input = data;
    input_left = size;
    reset();
    check_invariants();
    for (unsigned step = 0; step < STEPS_MAX && input_left; step++) {
        if (take() % 8 < 6) syscall_step();
        else event_step();
        check_invariants();
    }
    check_nothing_left();
    return 0;
}

#ifdef FUZZ_SEED
/* Built with -DFUZZ_SEED, this file is also the program that writes what the fuzzer
 * starts from:  <program> <seed directory>
 *
 * Each seed is a short life of the first task, written as the steps above read it: it
 * takes the machine out of its mailbox, makes and maps memory, starts a second task and
 * gives it room and time, and sends it something. A fuzzer finds a capability's ID by
 * chance no more than it finds a checksum; in a seed the ID is "what an earlier call
 * returned". */
static uint8_t seed[1024];
static size_t seed_length;
static void emit(uint8_t byte) { seed[seed_length++] = byte; }
static void small(uint8_t value) { emit(0); emit(value); }
static void result(uint8_t back) { emit(1); emit(back); }
static void edge(uint8_t which) { emit(7); emit(which); }
static void address(uint8_t which, uint8_t offset) { emit(3); emit(which); emit(offset); }
static void call(uint8_t cpu, uint8_t number) { emit(0); emit(cpu); emit(number); }
static void write_seed(const char *directory, const char *name) {
    char path[512];
    assert(snprintf(path, sizeof(path), "%s/%s", directory, name) < (int)sizeof(path));
    FILE *file = fopen(path, "wb");
    assert(file && fwrite(seed, 1, seed_length, file) == seed_length && fclose(file) == 0);
    seed_length = 0;
}

/* The first task takes the four capabilities it was handed: what they return is, in
 * order, the devices, the time slices nobody holds, the disk and the right to inspect
 * tasks, and they are results 0 to 3 from the next call on. */
enum { DEVICES, TIME, DISK, INSPECT, FIRST_OWN };
static void take_the_machine(void) {
    for (int i = 0; i < 4; i++) { call(0, SYS_CAP_RECV); small(0); small(0); small(0); small(0); }
}
static void nothing(void) { small(0); }
static void own_identity(void) { emit(9); emit(0); } /* EXO_OWN_IDENTITY */
_Static_assert(EXO_OWN_IDENTITY == UINT64_MAX, "the seeds say it so");
/* A task of the first one's: made, given room and a task of its own to spawn, a page of
 * code put into it, started, and given a time slice, so that it runs on the other CPU.
 * After the machine's four, result 4 is the slice, 5 the task and 6 the page. */
enum { SECOND_TASK = FIRST_OWN + 1, CODE_PAGE, READ_EXEC = CAP_RIGHT_READ | CAP_RIGHT_EXEC };
static void start_second_task(void) {
    call(0, SYS_TIME_SLICE); result(TIME); nothing(); nothing(); nothing();
    call(0, SYS_TASK_CREATE); nothing(); nothing(); own_identity(); nothing();
    call(0, SYS_ALLOWANCE); result(SECOND_TASK); small(16); small(1); nothing();
    call(0, SYS_CAP_MINT); small(CAP_FRAME); nothing(); small(CAP_RIGHT_ALL); nothing();
    call(0, SYS_TASK_MAP); result(SECOND_TASK); result(CODE_PAGE); address(8, 0); small(READ_EXEC);
    call(0, SYS_TASK_START); result(SECOND_TASK); address(8, 16); nothing(); nothing();
    call(0, SYS_CAP_GRANT); result(FIRST_OWN); result(SECOND_TASK); small(CAP_RIGHT_READ | CAP_RIGHT_GRANT); nothing();
}
static void found(uint8_t which, uint8_t word) { emit(8); emit(which); emit(word); } /* in its own memory */
/* Which results the frames are that the two tasks of the "family" seed send each other:
 * found by having the seed say its steps (FUZZ_SAY), and checked there. */
enum { SEED_SENT = 10, SEED_SENT_BACK = 14, SEED_SENT_BACK_AGAIN = 16, SEED_ENDPOINT = 7, SEED_ENDPOINT_RECEIVED = 9, SEED_QUEUE_BELL = 5, SEED_QUEUE_FRAME = 6 };

int main(int argc, char **argv) {
    assert(argc == 2);
    /* The machine: its devices listed, a line's capability made, the disk's copied. */
    take_the_machine();
    call(0, SYS_GETPID); nothing(); nothing(); nothing(); nothing();
    call(0, SYS_DEVICES); result(DEVICES); address(0, 0); small(4); nothing();
    call(0, SYS_DEVICE_CAP); result(DEVICES); small(CAP_IRQ); small(1); small(CAP_RIGHT_READ | CAP_RIGHT_GRANT);
    call(0, SYS_CAP_DUP); result(DISK); small(1); small(CAP_RIGHT_READ | CAP_RIGHT_GRANT); nothing();
    /* What cannot be copied: each of these is refused. */
    call(0, SYS_CAP_DUP); result(INSPECT); small(1); small(CAP_RIGHT_READ | CAP_RIGHT_GRANT); nothing();
    call(0, SYS_CAP_DUP); result(TIME); small(1); small(CAP_RIGHT_READ | CAP_RIGHT_GRANT); nothing();
    call(0, SYS_CAP_DUP); result(DEVICES); small(1); small(CAP_RIGHT_READ | CAP_RIGHT_GRANT); nothing();
    call(0, SYS_DOORBELL_SEND); nothing(); nothing(); nothing(); nothing();
    write_seed(argv[1], "machine");

    /* A frame of its own: made, mapped, written by three syscalls, unmapped, let go. */
    call(0, SYS_CAP_MINT); small(CAP_FRAME); nothing(); small(CAP_RIGHT_READ | CAP_RIGHT_WRITE); nothing();
    call(0, SYS_CAP_BIND); result(0); address(4, 0); small(CAP_RIGHT_READ | CAP_RIGHT_WRITE); nothing();
    call(0, SYS_MEM_INFO); address(4, 0); nothing(); nothing(); nothing();
    call(0, SYS_CAPS); nothing(); address(4, 0); small(8); nothing();
    call(0, SYS_PS); nothing(); address(4, 0); small(4); nothing();
    call(0, SYS_CAP_UNBIND); result(0); nothing(); nothing(); nothing();
    call(0, SYS_CAP_REVOKE); result(0); nothing(); nothing(); nothing();
    write_seed(argv[1], "frame");

    /* A second task, which runs on the other CPU. Then what the kernel writes for a task, into buffers that end
     * exactly where the task's stack page ends: one byte more is a fault. Then the two
     * send each other frames, the second task waits, and is ended. */
    take_the_machine();
    start_second_task();
    call(1, SYS_GETPID); nothing(); nothing(); nothing(); nothing();
    call(0, SYS_PS); result(INSPECT); address(1, 256 - sizeof(struct exo_task_info)); small(1); nothing();
    call(0, SYS_CAPS); nothing(); address(1, 0); small(256 / sizeof(struct exo_cap_info)); nothing();
    call(0, SYS_DEVICES); result(DEVICES); address(1, 256 - 3 * sizeof(struct exo_device)); small(3); nothing();
    call(0, SYS_CAP_MINT); small(CAP_FRAME); nothing(); small(CAP_RIGHT_ALL); nothing();
    call(0, SYS_GETPID); nothing(); nothing(); nothing(); nothing();
    call(0, SYS_CAP_SEND); result(SECOND_TASK); emit(1); emit(SEED_SENT); small(CAP_RIGHT_READ); nothing();
    call(1, SYS_CAP_RECV); nothing(); nothing(); nothing(); nothing();
    call(1, SYS_CAP_MINT); small(CAP_FRAME); nothing(); small(CAP_RIGHT_ALL); nothing();
    call(1, SYS_GETPID); nothing(); nothing(); nothing(); nothing();
    call(1, SYS_CAP_SEND); small(1); emit(1); emit(SEED_SENT_BACK); small(CAP_RIGHT_READ); nothing();
    call(1, SYS_CAP_MINT); small(CAP_FRAME); nothing(); small(CAP_RIGHT_ALL); nothing();
    call(1, SYS_GETPID); nothing(); nothing(); nothing(); nothing();
    call(1, SYS_CAP_SEND); small(1); emit(1); emit(SEED_SENT_BACK_AGAIN); small(CAP_RIGHT_READ); nothing();
    call(1, SYS_MAILBOX_WAIT); small(1); nothing(); nothing(); nothing();
    emit(6); emit(0); emit(0);                                                                    /* a tick */
    call(0, SYS_KILL); result(INSPECT); result(SECOND_TASK); nothing(); nothing();
    call(0, SYS_YIELD); nothing(); nothing(); nothing(); nothing();
    write_seed(argv[1], "family");

    /* A call and its answer. The second task makes an endpoint, sends it to the first
     * and waits for a call; the first calls it and waits in its turn; the second
     * finds the capability to answer with in the message the kernel wrote for it, and
     * answers. */
    take_the_machine();
    start_second_task();
    call(1, SYS_CAP_MINT); small(CAP_ENDPOINT); nothing(); small(CAP_RIGHT_WRITE | CAP_RIGHT_GRANT); nothing();
    call(1, SYS_GETPID); nothing(); nothing(); nothing(); nothing();
    call(1, SYS_CAP_SEND); small(1); result(SEED_ENDPOINT); small(CAP_RIGHT_WRITE); nothing();
    call(1, SYS_IPC_RECEIVE); small(EXO_IPC_ANY); address(0, 0); nothing(); nothing();
    call(0, SYS_CAP_RECV); nothing(); nothing(); nothing(); nothing();
    call(0, SYS_GETPID); nothing(); nothing(); nothing(); nothing();
    call(0, SYS_IPC_SENDREC); result(SEED_ENDPOINT_RECEIVED); address(0, 0); nothing(); nothing();
    /* The first task waits, so its CPU takes the second, which was waiting for a CPU. */
    call(0, SYS_IPC_REPLY); found(0, 1); address(0, 0); nothing(); nothing();
    call(0, SYS_GETPID); nothing(); nothing(); nothing(); nothing();
    call(1, SYS_GETPID); nothing(); nothing(); nothing(); nothing();
    call(1, SYS_IPC_REPLY); found(0, 1); address(0, 0); nothing(); nothing();   /* a second answer: refused */
    write_seed(argv[1], "call");

    /* The disk. Read and written in turn; then, with the disk on interrupts, a read
     * that waits for its answer, a write, and a request through a completion queue
     * with its doorbell, each answered by the disk afterwards. */
    take_the_machine();
    call(0, SYS_CAP_MINT); small(CAP_FRAME); nothing(); small(CAP_RIGHT_READ | CAP_RIGHT_WRITE); nothing(); /* 4 */
    call(0, SYS_CAP_BIND); result(FIRST_OWN); address(4, 0); small(CAP_RIGHT_READ | CAP_RIGHT_WRITE); nothing();
    call(0, SYS_DISK_READ); result(DISK); small(EXOFS_BASE_LBA); small(2); address(4, 0);
    call(0, SYS_DISK_WRITE); result(DISK); small(EXOFS_BASE_LBA + 1); small(1); address(4, 0);
    call(0, SYS_DISK_WRITE); result(DISK); small(EXOFS_BASE_LBA - 1); small(1); address(4, 0); /* below the filesystem: refused */
    call(0, SYS_DISK_WRITE); result(DISK); edge(EDGE_TABLES_LAST); small(2); address(4, 0);   /* over the end of its tables, */
    call(0, SYS_DISK_WRITE); result(DISK); edge(EDGE_TABLES_END); small(1); address(4, 0);    /* behind them */
    call(0, SYS_DISK_WRITE); result(DISK); edge(EDGE_BEFORE_DATA); small(1); address(4, 0);   /* and before its data: refused */
    call(0, SYS_DISK_WRITE); result(DISK); edge(EDGE_DATA); small(8); address(4, 0);
    call(0, SYS_DISK_READ); result(DISK); edge(EDGE_DISK_END); small(1); address(4, 0);       /* the sector after its last: refused */
    call(0, SYS_DISK_READ); result(DISK); edge(EDGE_DISK_END); small(8); address(4, 0);
    emit(6); emit(6); emit(0);                                                  /* interrupts on */
    call(0, SYS_DISK_READ); result(DISK); edge(EDGE_DISK_END); small(1); address(4, 0);       /* and refused again */
    call(0, SYS_DISK_WRITE); result(DISK); edge(EDGE_TABLES_END); small(1); address(4, 0);
    call(0, SYS_DISK_READ); result(DISK); small(EXOFS_BASE_LBA); small(8); address(4, 0);
    emit(6); emit(5); emit(0);                                                  /* the disk answers */
    call(0, SYS_DISK_WRITE); result(DISK); small(EXOFS_BASE_LBA + 2); small(1); address(4, 0);
    emit(6); emit(5); emit(0);
    call(0, SYS_CAP_MINT); small(CAP_DOORBELL); nothing(); small(CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT); nothing();
    call(0, SYS_CAP_MINT); small(CAP_FRAME); nothing(); small(CAP_RIGHT_READ | CAP_RIGHT_WRITE); nothing();
    call(0, SYS_CAP_BIND); result(SEED_QUEUE_FRAME); address(6, 0); small(CAP_RIGHT_READ | CAP_RIGHT_WRITE); nothing();
    call(0, SYS_BLOCK_BIND_CQ); result(DISK); address(6, 0); result(SEED_QUEUE_BELL); nothing();
    emit(6); emit(4); emit(0); emit(0); emit(0); emit(sizeof(struct user_block_req));            /* a request, on the stack */
    { struct user_block_req request = {.lba = EXOFS_BASE_LBA, .buf_vaddr = USER_SCRATCH_VADDR, .sector_count = 1, .caller_tag = 7};
      for (size_t i = 0; i < sizeof(request); i++) emit(((const uint8_t *)&request)[i]); }
    call(0, SYS_BLOCK_SUBMIT); result(DISK); address(0, 0); nothing(); nothing();
    emit(6); emit(5); emit(0);
    call(0, SYS_MAILBOX_TAKE_DOORBELLS); nothing(); nothing(); nothing(); nothing();
    call(0, SYS_BLOCK_SUBMIT); result(DISK); address(0, 0); nothing(); nothing();              /* and one never answered */
    write_seed(argv[1], "disk");

    /* A task that is ended while the disk still holds a request of its: the second task
     * is given a copy of the disk, asks for a sector and waits; the first ends it; only
     * then does the disk answer, into memory that must still be there. */
    take_the_machine();
    start_second_task();
    call(0, SYS_CAP_DUP); result(DISK); small(1); small(CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT); nothing();
    call(0, SYS_CAP_SEND); result(SECOND_TASK); result(FIRST_OWN + 3); small(CAP_RIGHT_READ | CAP_RIGHT_WRITE); nothing();
    call(1, SYS_CAP_RECV); nothing(); nothing(); nothing(); nothing();
    emit(6); emit(6); emit(0);                                                  /* interrupts on */
    call(1, SYS_DISK_READ); result(FIRST_OWN + 4); small(EXOFS_BASE_LBA); small(1); address(0, 0);
    call(0, SYS_KILL); result(INSPECT); result(SECOND_TASK); nothing(); nothing();
    emit(6); emit(5); emit(0);                                                  /* the disk answers */
    call(0, SYS_YIELD); nothing(); nothing(); nothing(); nothing();
    write_seed(argv[1], "ended");

    /* What a task may not do to another, where making one offers itself: pages that are
     * not to be given, or not there; a task that runs already; one's own spawner; and,
     * as an ordinary user, a task of root's. */
    take_the_machine();
    start_second_task();
    call(0, SYS_CAP_MINT); small(CAP_FRAME); nothing(); small(CAP_RIGHT_ALL); nothing();                   /* 7 */
    call(0, SYS_TASK_MAP); result(SECOND_TASK); result(7); address(6, 0); small(READ_EXEC);               /* it runs */
    call(0, SYS_TASK_START); result(SECOND_TASK); address(8, 0); nothing(); nothing();
    call(0, SYS_TASK_DROP); result(SECOND_TASK); nothing(); nothing(); nothing();
    call(0, SYS_TASK_CREATE); nothing(); nothing(); small(7); small(7);                                    /* 8 */
    call(0, SYS_TASK_MAP); result(8); result(7); address(8, 0); small(READ_EXEC);                          /* no room yet */
    call(0, SYS_ALLOWANCE); result(8); small(4); small(0); nothing();
    call(0, SYS_TASK_MAP); result(8); result(7); address(0, 0); small(READ_EXEC);                          /* on its stack */
    call(0, SYS_TASK_MAP); result(8); result(7); address(17, 0); small(READ_EXEC);                         /* the kernel's */
    call(0, SYS_TASK_MAP); result(8); result(7); address(8, 1); small(READ_EXEC);                          /* askew */
    call(0, SYS_CAP_BIND); result(7); address(4, 0); small(CAP_RIGHT_READ | CAP_RIGHT_WRITE); nothing();
    call(0, SYS_TASK_MAP); result(8); result(7); address(8, 0); small(READ_EXEC);                          /* still bound */
    call(0, SYS_CAP_UNBIND); result(7); nothing(); nothing(); nothing();
    call(1, SYS_TASK_MAP); result(8); result(7); address(8, 0); small(READ_EXEC);                          /* not its child */
    call(1, SYS_TASK_START); result(8); address(8, 0); nothing(); nothing();
    call(1, SYS_TASK_DROP); result(8); nothing(); nothing(); nothing();
    call(1, SYS_TASK_DROP); small(1); nothing(); nothing(); nothing();
    call(0, SYS_TASK_MAP); result(8); result(7); address(8, 0); small(READ_EXEC);                          /* taken */
    call(0, SYS_CAP_BIND); result(7); address(4, 0); small(CAP_RIGHT_READ | CAP_RIGHT_WRITE); nothing();   /* and gone */
    call(0, SYS_TASK_DROP); result(8); nothing(); nothing(); nothing();
    call(1, SYS_SET_IDENTITY); small(7); small(7); nothing(); nothing();
    call(1, SYS_TASK_CREATE); nothing(); nothing(); nothing(); nothing();
    call(1, SYS_TASK_CREATE); nothing(); nothing(); own_identity(); nothing();
    write_seed(argv[1], "making");

    /* The console's text, read back by who may: a position and a buffer of its own. */
    take_the_machine();
    call(0, SYS_PRINT); address(0, 0); nothing(); nothing(); nothing();
    call(0, SYS_WRITE); small(1); address(0, 0); small(16); nothing();
    call(0, SYS_CONSOLE_READ); result(INSPECT); address(0, 64); address(0, 128); small(64);
    call(0, SYS_CONSOLE_READ); result(INSPECT); address(0, 64); address(1, 1); small(255); /* to the page's end */
    write_seed(argv[1], "console");

    /* Who a task is: it gives up being root, and asks to be root again. */
    call(0, SYS_SET_IDENTITY); small(7); small(7); nothing(); nothing();
    call(0, SYS_SET_IDENTITY); nothing(); nothing(); nothing(); nothing();
    write_seed(argv[1], "identity");

    /* Doorbells, notifications, the clock, randomness, and a wait that nothing ends. */
    call(0, SYS_DOORBELL_SEND); nothing(); nothing(); nothing(); nothing();
    call(0, SYS_MAILBOX_TAKE_DOORBELLS); nothing(); nothing(); nothing(); nothing();
    call(0, SYS_CAP_NOTIFY); nothing(); nothing(); nothing(); nothing();
    call(0, SYS_TICKS); nothing(); nothing(); nothing(); nothing();
    call(0, SYS_ENTROPY); nothing(); nothing(); nothing(); nothing();
    take_the_machine();
    call(0, SYS_MAILBOX_WAIT); small(1); nothing(); nothing(); nothing();
    write_seed(argv[1], "wait");
    return 0;
}
#endif
