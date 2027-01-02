/* Host test of the RISC-V page tables, with the 64-bit CPU's (Sv39) and, built as a program
 * of 32 bits, with the 32-bit one's (Sv32): what the kernel's root maps, what a task's
 * address space adds to it and frees again, and which pages a task may touch. Frames are
 * host memory, which the adapter reaches at its own addresses as it does RAM. */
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
#define SV39  (sizeof(uintptr_t) == 8)
/* Any frame's address, beyond 4 GiB with either kind: the tables only record it. */
#define PHYS  (SV39 ? 0x812345000ULL : 0x312345000ULL)
/* Tables between a root and the ones that map single pages, on the way to one page. */
#define MIDDLE_TABLES (SV39 ? 1U : 0U)

static uint64_t kernel; /* the kernel's root table */

static uint64_t leaf_of(uint64_t space, uint64_t virt_addr) {
    uint64_t size;
    const page_entry_t *leaf = find_leaf(space, virt_addr, &size);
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
    /* A 4 KiB page cannot be mapped where a leaf of the root already is, and unmapping one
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
    assert(allocated == before + 2 + MIDDLE_TABLES + 2); /* the two pages have a table each */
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
    /* The tables made on the way say nothing of any other page, to their last entry. */
    for (uint64_t page = CODE + PAGE_SIZE; page < CODE + PT_ENTRIES * PAGE_SIZE; page += PAGE_SIZE)
        assert(mmu_virt_to_phys(first, page) == 0);
    assert(mmu_virt_to_phys(first, ARCH_USER_VADDR_MAX - PAGE_SIZE) == 0);
    /* A page the kernel maps for itself inside the user gigabyte is not a task's. */
    assert(mmu_map_page(first, CODE + PAGE_SIZE, PHYS, R | W));
    assert(!mmu_check_user_page(first, CODE + PAGE_SIZE, false));

    /* The other task sees none of it. */
    assert(mmu_virt_to_phys(second, CODE) == 0 && !mmu_check_user_page(second, STACK, false));
    /* Mapped twice: refused, and the first mapping stands. */
    assert(!mmu_map_page(first, CODE, PHYS + 0x5000, USER | R));
    assert(mmu_virt_to_phys(first, CODE) == PHYS);
    /* Outside what the paging mode translates: refused, and nothing is allocated for it. */
    const uint64_t limit = SV39 ? 1ULL << 38 : 1ULL << 32;
    unsigned tables = allocated;
    assert(!mmu_map_page(first, limit, PHYS, R) && !mmu_map_page(first, ~0ULL << 12, PHYS, R));
    assert(mmu_virt_to_phys(first, limit) == 0 && !mmu_check_user_page(first, ~0ULL << 12, false));
    mmu_unmap_page(first, limit);
    assert(allocated == tables);
    /* Nor is such an address the one inside that shares the bits the tables go by: it is
     * not found where that one is mapped, and unmapping it takes nothing away. */
    uint64_t above = 2 * limit + CODE, upper_half = ~0ULL * (2 * limit) + STACK;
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

/* Remove from the kernel's root the tables that map `virt_addr` in 4 KiB pages. */
static void free_tables_under(unsigned root_index, uint64_t virt_addr) {
    const page_entry_t *under = table_at(entry_phys(table_at(kernel)[root_index]));
    if (MIDDLE_TABLES) pmm_free_frame(entry_phys(under[index_at(virt_addr, 1)]));
    pmm_free_frame(entry_phys(table_at(kernel)[root_index]));
    table_at(kernel)[root_index] = 0;
}

/* The kernel maps a device in 4 KiB pages above its RAM. Tasks created
 * afterwards share that table: destroying one must not free it, whatever the CPU has
 * done to the accessed bit of either copy of the entry that points at it. */
static void test_shared_kernel_table(void) {
    const uint64_t device = 0xD0000000ULL, registers = 0x30000000ULL;
    unsigned before = allocated;
    assert(mmu_map_page(kernel, device, registers, R | W));
    unsigned with_tables = allocated;
    assert(with_tables == before + MIDDLE_TABLES + 1);
    unsigned root_index = index_at(device, ROOT);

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
     * starts with that gigabyte empty: its first page, its last, and one between, which
     * with Sv32 are in root entries of their own. */
    const uint64_t user_pages[] = {CODE, STACK, ARCH_USER_VADDR_MAX - PAGE_SIZE};
    for (unsigned i = 0; i < 3; i++) {
        assert(mmu_map_page(kernel, user_pages[i], PHYS, R | W));
        task = mmu_create_address_space(kernel);
        assert(task && mmu_virt_to_phys(task, user_pages[i]) == 0);
        assert(mmu_virt_to_phys(task, device) == registers);
        mmu_destroy_address_space(task, kernel);
        free_tables_under(index_at(user_pages[i], ROOT), user_pages[i]);
    }

    /* Put the kernel root back as it was, for the checks that follow. */
    free_tables_under(root_index, device);
    assert(allocated == before);
}

static void test_out_of_frames(void) {
    uint64_t task = mmu_create_address_space(kernel);
    assert(task);
    unsigned before = allocated;
    frames_left = MIDDLE_TABLES; /* none for the table that would map the page */
    assert(!mmu_map_page(task, CODE, PHYS, USER | R));
    assert(mmu_virt_to_phys(task, CODE) == 0);
    frames_left = 0;
    assert(mmu_create_address_space(kernel) == 0);
    frames_left = 1000;
    /* The half-built path is the space's and goes with it. */
    assert(allocated == before + MIDDLE_TABLES);
    mmu_destroy_address_space(task, kernel);
    assert(allocated == before - 1);
}

static void test_switching(void) {
    uint64_t task = mmu_create_address_space(kernel);
    assert(task && mmu_current_space() == 0); /* paging is off until a root is loaded */
    mmu_switch_space(kernel);
    /* The mode is satp's top four bits with Sv39 and its top bit with Sv32. */
    assert(mmu_current_space() == kernel && flushed_everything == 1);
    assert(SV39 ? fake_satp >> 60 == 8 : fake_satp >> 31 == 1);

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

/* The kernel maps all of RAM, in the largest pages there are, and no further than the
 * paging mode reaches: the device tree lies at the top of RAM, outside the window the
 * frame allocator manages. */
static void test_kernel_root_covers_ram(void) {
    uint64_t root = pmm_alloc_frame();
    const uint64_t page = SV39 ? 1ULL << 30 : 4ULL << 20, end = 0xC0000000ULL;
    riscv_kernel_root_init(table_at(root), end);
    assert(mmu_virt_to_phys(root, end - 1) == end - 1 && mmu_virt_to_phys(root, end) == 0);
    riscv_kernel_root_init(table_at(root), end + 1);              /* one byte into the next page */
    assert(mmu_virt_to_phys(root, end + page - 1) == end + page - 1);
    assert(mmu_virt_to_phys(root, end + page) == 0 && !mmu_check_user_page(root, end, false));
    riscv_kernel_root_init(table_at(root), 0x100000000ULL);       /* 2 GiB: as far as 32 bits go */
    assert(mmu_virt_to_phys(root, 0xFFFFFFFFULL) == 0xFFFFFFFFULL && mmu_virt_to_phys(root, 0x100000000ULL) == 0);
    riscv_kernel_root_init(table_at(root), ~0ULL);                /* more than any mode reaches */
    if (SV39) {
        assert(mmu_virt_to_phys(root, (1ULL << 38) - 1) == (1ULL << 38) - 1);
        assert(table_at(root)[PT_ENTRIES / 2] == 0 && table_at(root)[PT_ENTRIES - 1] == 0);
    } else {
        assert(mmu_virt_to_phys(root, 0xFFFFFFFFULL) == 0xFFFFFFFFULL);
    }
    assert(mmu_virt_to_phys(root, 0x3FFFFFFFULL) == 0x3FFFFFFFULL); /* the last device address */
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
    printf("RISC-V page table tests passed (%s)\n", PAGING_NAME);
    return 0;
}
