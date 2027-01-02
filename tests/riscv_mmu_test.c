/* Host test of the RISC-V page tables (Sv39): what the kernel's root maps, what a task's
 * address space adds to it and frees again, and which pages a task may touch. Frames
 * are host memory, which the adapter reaches at its own addresses as it does RAM. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../adapters/arch/riscv_common/mmu.c"

static unsigned allocated, frames_left = 1000;

uint64_t pmm_alloc_frame(void) {
    if (!frames_left) return 0;
    frames_left--;
    void *frame = aligned_alloc(PAGE_SIZE, PAGE_SIZE);
    assert(frame);
    memset(frame, 0xFF, PAGE_SIZE); /* every entry looks valid until the taker clears it */
    allocated++;
    return (uint64_t)(uintptr_t)frame;
}

void pmm_free_frame(uint64_t frame) {
    assert(frame && allocated);
    allocated--;
    free((void *)(uintptr_t)frame);
}

enum { USER = MMU_MAP_USER, R = MMU_MAP_READ, W = MMU_MAP_WRITE, X = MMU_MAP_EXEC };
#define CODE  USER_CODE_BASE
#define STACK USER_STACK_VADDR
#define PHYS  0x812345000ULL /* any frame's address: the tables only record it */

static uint64_t kernel; /* the kernel's root table */

static uint64_t leaf_of(uint64_t space, uint64_t virt_addr) {
    uint64_t size;
    const uint64_t *leaf = find_leaf(space, virt_addr, &size);
    assert(leaf);
    return *leaf;
}

static void test_kernel_root(void) {
    /* RAM and the devices, at their own addresses, and closed to user mode. */
    assert(mmu_virt_to_phys(kernel, 0x80201234ULL) == 0x80201234ULL);
    assert(mmu_virt_to_phys(kernel, 0xBFFFFFFFULL) == 0xBFFFFFFFULL);
    assert(mmu_virt_to_phys(kernel, 0x10000005ULL) == 0x10000005ULL); /* the UART */
    assert(mmu_virt_to_phys(kernel, 0x0C000000ULL) == 0x0C000000ULL); /* the PLIC */
    assert(!mmu_check_user_page(kernel, 0x80201234ULL, false));
    assert(!mmu_check_user_page(kernel, 0x10000000ULL, false));
    /* Nothing else: no user addresses, nothing above the end of RAM. */
    assert(mmu_virt_to_phys(kernel, CODE) == 0 && mmu_virt_to_phys(kernel, 0xC0000000ULL) == 0);
    /* The kernel executes RAM and never its devices; both are born accessed and dirty. */
    uint64_t ram = leaf_of(kernel, 0x80200000ULL), devices = leaf_of(kernel, 0x10000000ULL);
    assert((ram & (PTE_R | PTE_W | PTE_X | PTE_U)) == (PTE_R | PTE_W | PTE_X));
    assert((devices & (PTE_R | PTE_W | PTE_X | PTE_U)) == (PTE_R | PTE_W));
    assert((ram & (PTE_A | PTE_D | PTE_G)) == (PTE_A | PTE_D | PTE_G));
    /* A 4 KiB page cannot be mapped where a gigabyte leaf already is, and unmapping one
     * there takes nothing away. */
    assert(!mmu_map_page(kernel, 0x80400000ULL, PHYS, R | W));
    mmu_unmap_page(kernel, 0x80400000ULL);
    assert(mmu_virt_to_phys(kernel, 0x80400000ULL) == 0x80400000ULL);
    assert(allocated == 1);
}

static void test_task_space(void) {
    unsigned before = allocated;
    uint64_t first = mmu_create_address_space(kernel);
    uint64_t second = mmu_create_address_space(kernel);
    assert(first && second && allocated == before + 2);
    /* A task's space has the kernel's mappings and, to begin with, no user page. */
    assert(mmu_virt_to_phys(first, 0x80201234ULL) == 0x80201234ULL);
    assert(mmu_virt_to_phys(first, 0x10000000ULL) == 0x10000000ULL);
    assert(mmu_virt_to_phys(first, CODE) == 0 && !mmu_check_user_page(first, CODE, false));

    /* Code: read and execute. Stack: read and write. Each kind of page as asked for. */
    assert(mmu_map_page(first, CODE, PHYS, USER | R | X));
    assert(mmu_map_page(first, STACK, PHYS + PAGE_SIZE, USER | R | W));
    assert(allocated == before + 2 + 3); /* one middle table, two leaf tables */
    assert(mmu_virt_to_phys(first, CODE + 0x123) == PHYS + 0x123);
    assert(mmu_virt_to_phys(first, STACK + 0xFFF) == PHYS + PAGE_SIZE + 0xFFF);
    assert(mmu_check_user_page(first, CODE, false) && !mmu_check_user_page(first, CODE, true));
    assert(mmu_check_user_page(first, STACK, true));
    uint64_t code = leaf_of(first, CODE), stack = leaf_of(first, STACK);
    assert((code & 0xFF) == (PTE_V | PTE_R | PTE_X | PTE_U | PTE_A));
    assert((stack & 0xFF) == (PTE_V | PTE_R | PTE_W | PTE_U | PTE_A | PTE_D));
    /* Shared code does not always say "read" (a task's code is bound as "user,
     * execute"): every page is readable all the same, as it is on a PC. An entry
     * without R, W or X would not be a page at all. */
    assert(mmu_map_page(first, STACK + PAGE_SIZE, PHYS, USER | W));
    assert((leaf_of(first, STACK + PAGE_SIZE) & PTE_LEAF) == (PTE_R | PTE_W));
    assert(mmu_map_page(first, STACK + 2 * PAGE_SIZE, PHYS, USER | X));
    assert((leaf_of(first, STACK + 2 * PAGE_SIZE) & PTE_LEAF) == (PTE_R | PTE_X));
    assert(mmu_map_page(first, STACK + 3 * PAGE_SIZE, PHYS, USER));
    assert((leaf_of(first, STACK + 3 * PAGE_SIZE) & PTE_LEAF) == PTE_R &&
           mmu_check_user_page(first, STACK + 3 * PAGE_SIZE, false) &&
           mmu_virt_to_phys(first, STACK + 3 * PAGE_SIZE) == PHYS);
    /* A page the kernel maps for itself inside the user gigabyte is not a task's. */
    assert(mmu_map_page(first, CODE + PAGE_SIZE, PHYS, R | W));
    assert(!mmu_check_user_page(first, CODE + PAGE_SIZE, false));

    /* The other task sees none of it. */
    assert(mmu_virt_to_phys(second, CODE) == 0 && !mmu_check_user_page(second, STACK, false));
    /* Mapped twice: refused, and the first mapping stands. */
    assert(!mmu_map_page(first, CODE, PHYS + 0x5000, USER | R));
    assert(mmu_virt_to_phys(first, CODE) == PHYS);
    /* Outside the 39-bit lower half: refused, and nothing is allocated for it. */
    unsigned tables = allocated;
    assert(!mmu_map_page(first, 1ULL << 38, PHYS, R) && !mmu_map_page(first, ~0ULL << 12, PHYS, R));
    assert(mmu_virt_to_phys(first, 1ULL << 38) == 0 && !mmu_check_user_page(first, ~0ULL << 12, false));
    mmu_unmap_page(first, 1ULL << 38);
    assert(allocated == tables);
    /* Nor is such an address the one inside the half that shares its low 39 bits: it is
     * not found where that one is mapped, and unmapping it takes nothing away. */
    uint64_t above = (1ULL << 39) + CODE, upper_half = (~0ULL << 39) + STACK;
    assert(mmu_virt_to_phys(first, above) == 0 && !mmu_check_user_page(first, above, false));
    assert(mmu_virt_to_phys(first, upper_half) == 0 && !mmu_check_user_page(first, upper_half, false));
    mmu_unmap_page(first, above);
    mmu_unmap_page(first, upper_half);
    assert(mmu_virt_to_phys(first, CODE) == PHYS && mmu_virt_to_phys(first, STACK) == PHYS + PAGE_SIZE);

    /* Unmapping takes the page away and nothing else; unmapping nothing is harmless. */
    mmu_unmap_page(first, CODE);
    mmu_unmap_page(first, CODE);
    mmu_unmap_page(second, STACK);
    assert(mmu_virt_to_phys(first, CODE) == 0 && mmu_virt_to_phys(first, STACK) == PHYS + PAGE_SIZE);
    assert(mmu_map_page(first, CODE, PHYS, USER | R | X));

    /* Destroying a space frees its tables and leaves the kernel's alone. */
    mmu_destroy_address_space(first, kernel);
    mmu_destroy_address_space(second, kernel);
    assert(allocated == before);
    assert(mmu_virt_to_phys(kernel, 0x80201234ULL) == 0x80201234ULL);
    mmu_destroy_address_space(kernel, kernel);
    mmu_destroy_address_space(0, kernel);
    assert(allocated == before);
}

/* Remove from the kernel's root the two tables that map `virt_addr` in 4 KiB pages. */
static void free_tables_under(unsigned root_index, uint64_t virt_addr) {
    uint64_t *middle = table_at(entry_phys(table_at(kernel)[root_index]));
    pmm_free_frame(entry_phys(middle[index_at(virt_addr, 1)]));
    pmm_free_frame(entry_phys(table_at(kernel)[root_index]));
    table_at(kernel)[root_index] = 0;
}

/* The kernel maps a device in 4 KiB pages above its two gigabyte leaves. Tasks created
 * afterwards share that table: destroying one must not free it, whatever the CPU has
 * done to the accessed bit of either copy of the entry that points at it. */
static void test_shared_kernel_table(void) {
    const uint64_t device = 0x100000000ULL, registers = 0x30000000ULL;
    unsigned before = allocated;
    assert(mmu_map_page(kernel, device, registers, R | W));
    unsigned with_tables = allocated;
    assert(with_tables == before + 2);
    unsigned root_index = index_at(device, 2);

    uint64_t task = mmu_create_address_space(kernel);
    assert(task && mmu_virt_to_phys(task, device) == registers);
    table_at(task)[root_index] |= PTE_A;
    mmu_destroy_address_space(task, kernel);
    assert(allocated == with_tables && mmu_virt_to_phys(kernel, device) == registers);

    table_at(kernel)[root_index] |= PTE_A;
    task = mmu_create_address_space(kernel);
    assert(task);
    table_at(task)[root_index] &= ~PTE_A;
    mmu_destroy_address_space(task, kernel);
    assert(allocated == with_tables && mmu_virt_to_phys(kernel, device) == registers);

    /* Whatever the kernel's root holds in the gigabyte of user addresses, a new task
     * starts with that gigabyte empty. */
    assert(mmu_map_page(kernel, CODE, PHYS, R | W));
    task = mmu_create_address_space(kernel);
    assert(task && mmu_virt_to_phys(task, CODE) == 0 && mmu_virt_to_phys(task, device) == registers);
    mmu_destroy_address_space(task, kernel);

    /* Put the kernel root back as it was, for the checks that follow. */
    free_tables_under(root_index, device);
    free_tables_under(index_at(CODE, 2), CODE);
    assert(allocated == before);
}

static void test_out_of_frames(void) {
    uint64_t task = mmu_create_address_space(kernel);
    assert(task);
    unsigned before = allocated;
    frames_left = 1; /* enough for the middle table, not for the leaf table */
    assert(!mmu_map_page(task, CODE, PHYS, USER | R));
    assert(mmu_virt_to_phys(task, CODE) == 0);
    frames_left = 0;
    assert(mmu_create_address_space(kernel) == 0);
    frames_left = 1000;
    /* The half-built path is the space's and goes with it. */
    assert(allocated == before + 1);
    mmu_destroy_address_space(task, kernel);
    assert(allocated == before - 1);
}

static void test_switching(void) {
    uint64_t task = mmu_create_address_space(kernel);
    assert(task && mmu_current_space() == 0); /* paging is off until a root is loaded */
    mmu_switch_space(kernel);
    assert(mmu_current_space() == kernel && fake_satp >> 60 == 8 && flushed_everything == 1);

    /* A change to the space that is loaded drops the page from the TLB; a change to
     * another space has nothing to drop. */
    flushed_pages = 0;
    assert(mmu_map_page(task, CODE, PHYS, USER | R));
    mmu_unmap_page(task, CODE);
    assert(flushed_pages == 0);
    mmu_switch_space(task);
    assert(mmu_current_space() == task);
    assert(mmu_map_page(task, CODE, PHYS, USER | R));
    mmu_unmap_page(task, CODE);
    mmu_flush_page(CODE);
    assert(flushed_pages == 3);
    mmu_switch_space(kernel);
    mmu_destroy_address_space(task, kernel);
}

/* The kernel maps all of RAM, in whole gigabytes, and no further than Sv39 reaches: the
 * device tree lies at the top of RAM, outside the window the frame allocator manages. */
static void test_kernel_root_covers_ram(void) {
    uint64_t root = pmm_alloc_frame();
    riscv_kernel_root_init(table_at(root), 0x100000000ULL);       /* 2 GiB of RAM */
    assert(mmu_virt_to_phys(root, 0xFFE00000ULL) == 0xFFE00000ULL);
    assert(mmu_virt_to_phys(root, 0x100000000ULL) == 0);
    riscv_kernel_root_init(table_at(root), 0x100000001ULL);       /* one byte into the next */
    assert(mmu_virt_to_phys(root, 0x13FFFFFFFULL) == 0x13FFFFFFFULL);
    assert(mmu_virt_to_phys(root, 0x140000000ULL) == 0 && !mmu_check_user_page(root, 0x100000000ULL, false));
    riscv_kernel_root_init(table_at(root), ~0ULL);                /* more than Sv39 reaches */
    assert(mmu_virt_to_phys(root, SV39_LIMIT - 1) == SV39_LIMIT - 1);
    assert(table_at(root)[ENTRIES / 2] == 0 && table_at(root)[ENTRIES - 1] == 0);
    assert(mmu_virt_to_phys(root, CODE) == 0);                    /* user addresses stay empty */
    riscv_kernel_root_init(table_at(root), ARCH_RAM_BASE);        /* no RAM at all */
    assert(mmu_virt_to_phys(root, ARCH_RAM_BASE) == 0);
    pmm_free_frame(root);
}

int main(void) {
    kernel = pmm_alloc_frame();
    riscv_kernel_root_init(table_at(kernel), ARCH_RAM_BASE + GIGABYTE);
    test_kernel_root_covers_ram();
    test_kernel_root();
    test_task_space();
    test_shared_kernel_table();
    test_out_of_frames();
    test_switching();
    pmm_free_frame(kernel);
    assert(allocated == 0);
    puts("RISC-V page table tests passed");
    return 0;
}
