/* Host test of the 32-bit PC's page tables (PAE), as a program of 32 bits: frames are host
 * memory, which the adapter reaches at its own addresses as it does RAM. What the tables
 * say is read by a walk of the test's own, written from the CPU's manual (Intel SDM, volume
 * 3, "PAE Paging") and not from the kernel's. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../adapters/arch/x86_32/mmu.c"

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
    assert(frame && !(frame % PAGE_SIZE) && allocated);
    allocated--;
    memset((void *)(uintptr_t)frame, 0xFF, PAGE_SIZE);
    free((void *)(uintptr_t)frame);
}

enum { USER = MMU_MAP_USER, R = MMU_MAP_READ, W = MMU_MAP_WRITE, X = MMU_MAP_EXEC, NC = MMU_MAP_NOCACHE };
#define CODE   0x40000000ULL
#define STACK  0x50000000ULL
#define LAST   0x7FFFF000ULL
#define PHYS   0x812345000ULL /* any frame's address: an entry holds more than 32 bits of it */
#define LAPIC  0xFEE00000ULL
#define DEVICE 0x80000000ULL

/* ---- The CPU ---- */
enum access { READ = 0, WRITE = 1, EXECUTE = 2, BY_USER = 4 };
#define NO_PAGE UINT64_MAX

static uint64_t bits(uint64_t value, unsigned high, unsigned low) {
    return value >> low & ((1ULL << (high - low + 1)) - 1);
}

/* Where the CPU goes for `address`, with the root it read when CR3 was loaded; NO_PAGE for
 * a page fault. An entry with a reserved bit set is a fault of its own, which is never
 * right. `uncached` is whether the last entry turns the caches off. */
static uint64_t cpu(uint32_t address, unsigned access, bool *uncached) {
    uint64_t root = loaded_root[bits(address, 31, 30)];
    if (!(root & 1)) return NO_PAGE;
    assert(!bits(root, 2, 1) && !bits(root, 8, 5) && !bits(root, 63, 52));
    uint64_t pde = ((const uint64_t *)(uintptr_t)(bits(root, 51, 12) << 12))[bits(address, 29, 21)];
    if (!(pde & 1)) return NO_PAGE;
    assert(!bits(pde, 62, 52));
    bool large = bits(pde, 7, 7);
    uint64_t last = large ? pde : ((const uint64_t *)(uintptr_t)(bits(pde, 51, 12) << 12))[bits(address, 20, 12)];
    if (!(last & 1)) return NO_PAGE;
    assert(!bits(last, 62, 52) && (!large || !bits(last, 20, 13)));
    uint64_t both = pde & last; /* writing and user mode must be allowed at both levels */
    if ((access & WRITE) && !bits(both, 1, 1)) return NO_PAGE;
    if ((access & BY_USER) && !bits(both, 2, 2)) return NO_PAGE;
    if ((access & EXECUTE) && (pde | last) >> 63) return NO_PAGE;
    if (uncached) *uncached = bits(last, 4, 3) == 3;
    return large ? bits(last, 51, 21) << 21 | bits(address, 20, 0) : bits(last, 51, 12) << 12 | bits(address, 11, 0);
}

static bool reaches(uint64_t address, unsigned access, uint64_t phys) {
    return cpu((uint32_t)address, access, 0) == phys;
}
static bool faults(uint64_t address, unsigned access) {
    return cpu((uint32_t)address, access, 0) == NO_PAGE;
}

/* ---- What the boot loader leaves (adapters/boot/stage2.asm) ---- */
static uint64_t kernel, kernel_directories[3];

static void boot(void) {
    kernel = pmm_alloc_frame();
    memset((void *)(uintptr_t)kernel, 0, PAGE_SIZE);
    static const unsigned place[3] = {0, 2, 3};
    for (unsigned i = 0; i < 3; i++) {
        kernel_directories[i] = pmm_alloc_frame();
        memset((void *)(uintptr_t)kernel_directories[i], 0, PAGE_SIZE);
        ((uint64_t *)(uintptr_t)kernel)[place[i]] = kernel_directories[i] | 1;
    }
    for (unsigned i = 0; i < 512; i++)
        ((uint64_t *)(uintptr_t)kernel_directories[0])[i] = (uint64_t)i << 21 | 0x83;
    mmu_switch_space(kernel);
    assert(mmu_current_space() == kernel);
}

static void test_kernel_space(void) {
    /* RAM at its own addresses, and closed to user mode. */
    assert(mmu_virt_to_phys(kernel, 0x00301234) == 0x00301234 && reaches(0x00301234, WRITE, 0x00301234));
    assert(mmu_virt_to_phys(kernel, 0x3FFFFFFF) == 0x3FFFFFFF && reaches(0x3FFFFFFF, EXECUTE, 0x3FFFFFFF));
    assert(faults(0x00301234, BY_USER) && !mmu_check_user_page(kernel, 0x00301000, false));
    /* A 4 KiB page is not mapped inside one of 2 MiB, and unmapping one takes nothing away. */
    assert(!mmu_map_page(kernel, 0x00400000, PHYS, R | W));
    mmu_unmap_page(kernel, 0x00400000);
    assert(mmu_virt_to_phys(kernel, 0x00400000) == 0x00400000 && allocated == 4);
    /* No user address, and none can be given to it. */
    assert(mmu_virt_to_phys(kernel, CODE) == 0 && faults(CODE, READ));
    assert(!mmu_map_page(kernel, CODE, PHYS, USER | R) && !mmu_map_page(kernel, LAST, PHYS, R));
    mmu_unmap_page(kernel, CODE);
    assert(!mmu_check_user_page(kernel, CODE, false) && allocated == 4);
}

/* The registers of a device, mapped while the kernel runs in its own space, are there at
 * once, in every task's space, one made before it among them. */
static void test_device_registers(void) {
    uint64_t early = mmu_create_address_space(kernel);
    unsigned before = allocated;
    bool uncached = false;
    flushed_pages = 0;
    assert(mmu_map_page(kernel, LAPIC, LAPIC, R | W | NC) && mmu_map_page(kernel, DEVICE, 0xFEBF1000ULL, R | NC));
    assert(allocated == before + 2 && flushed_pages == 2);
    assert(cpu(LAPIC + 0xB0, WRITE, &uncached) == LAPIC + 0xB0 && uncached);
    assert(faults(LAPIC, BY_USER) && faults(LAPIC, EXECUTE) && faults(DEVICE, WRITE));
    uint64_t late = mmu_create_address_space(kernel);
    const uint64_t spaces[] = {early, late};
    for (unsigned i = 0; i < 2; i++) {
        mmu_switch_space(spaces[i]);
        assert(reaches(LAPIC, WRITE, LAPIC) && reaches(DEVICE + 4, READ, 0xFEBF1004ULL));
        assert(faults(DEVICE, READ | BY_USER) && !mmu_check_user_page(spaces[i], DEVICE, false));
        assert(mmu_virt_to_phys(spaces[i], DEVICE + 4) == 0xFEBF1004ULL);
        assert(faults(DEVICE + PAGE_SIZE, READ));
    }
    /* Ending a task leaves them. */
    mmu_switch_space(kernel);
    mmu_destroy_address_space(early, kernel);
    mmu_destroy_address_space(late, kernel);
    assert(allocated == before + 2 - 2 && reaches(LAPIC, WRITE, LAPIC) && reaches(DEVICE, READ, 0xFEBF1000ULL));
    mmu_unmap_page(kernel, DEVICE);
    assert(faults(DEVICE, READ) && reaches(LAPIC, READ, LAPIC));
}

static void test_task_space(void) {
    unsigned before = allocated;
    uint64_t first = mmu_create_address_space(kernel), second = mmu_create_address_space(kernel);
    assert(first && second && allocated == before + 4);
    mmu_switch_space(first);
    /* The kernel is there, closed to the task, and the task has nothing yet. */
    assert(reaches(0x00100000, EXECUTE, 0x00100000) && faults(0x00100000, BY_USER));
    for (uint64_t page = CODE; page <= LAST; page += 0x200000)
        assert(faults(page, READ) && mmu_virt_to_phys(first, page) == 0);

    /* Each kind of page as asked for, and seen by the CPU with no other load of CR3. */
    assert(mmu_map_page(first, CODE, PHYS, USER | R | X));
    assert(mmu_map_page(first, STACK, PHYS + PAGE_SIZE, USER | R | W));
    assert(mmu_map_page(first, LAST, PHYS + 2 * PAGE_SIZE, USER | R));
    assert(mmu_map_page(first, LAST - PAGE_SIZE, 0xB8000, USER | R | W | NC));
    assert(allocated == before + 4 + 3); /* a table for each of three places */
    assert(reaches(CODE + 0x123, EXECUTE | BY_USER, PHYS + 0x123) && faults(CODE, WRITE | BY_USER));
    assert(reaches(STACK + 0xFFF, WRITE | BY_USER, PHYS + PAGE_SIZE + 0xFFF) && faults(STACK, EXECUTE | BY_USER));
    assert(reaches(LAST, READ | BY_USER, PHYS + 2 * PAGE_SIZE) && faults(LAST, WRITE) && faults(LAST, EXECUTE));
    bool uncached;
    assert(cpu((uint32_t)(LAST - PAGE_SIZE), WRITE | BY_USER, &uncached) == 0xB8000 && uncached);
    assert(cpu((uint32_t)STACK, READ, &uncached) != NO_PAGE && !uncached);
    assert(mmu_virt_to_phys(first, CODE + 0x123) == PHYS + 0x123);
    assert(mmu_check_user_page(first, CODE, false) && !mmu_check_user_page(first, CODE, true));
    assert(mmu_check_user_page(first, STACK, true) && !mmu_check_user_page(first, LAST, true));
    for (uint64_t page = CODE + PAGE_SIZE; page < CODE + 0x400000; page += PAGE_SIZE)
        assert(faults(page, READ) && !mmu_check_user_page(first, page, false));

    /* A page of user mode's lies among the user addresses, and no other page does. */
    const uint64_t outside[] = {0x3FFFF000ULL, 0x80001000ULL, LAPIC + PAGE_SIZE, 0x100000000ULL, 0x140000000ULL,
                                0xFFFFFFFF40000000ULL, ~0ULL << 12};
    unsigned tables = allocated;
    for (unsigned i = 0; i < sizeof(outside) / sizeof(outside[0]); i++) {
        assert(!mmu_map_page(first, outside[i], PHYS, USER | R | W));
        assert(!mmu_check_user_page(first, outside[i], false));
    }
    assert(!mmu_map_page(first, CODE + PAGE_SIZE, PHYS, R | W));
    /* An address beyond 32 bits is not the one inside that shares its lower half. */
    assert(!mmu_map_page(first, 0x1F0000000ULL, PHYS, R) && mmu_virt_to_phys(first, 0x100000000ULL + CODE) == 0);
    mmu_unmap_page(first, 0x100000000ULL + CODE);
    assert(allocated == tables && reaches(CODE, READ, PHYS));

    /* Mapped twice: refused, and the first mapping stands. */
    assert(!mmu_map_page(first, CODE, PHYS + 0x5000, USER | R | W) && reaches(CODE, READ, PHYS) && faults(CODE, WRITE));
    /* The other task sees none of it. */
    assert(mmu_virt_to_phys(second, CODE) == 0 && !mmu_check_user_page(second, STACK, false));
    mmu_switch_space(second);
    assert(faults(CODE, READ) && faults(STACK, READ));

    /* A change to the space that is loaded drops the page from the TLB; a change to
     * another has nothing to drop. */
    flushed_pages = 0;
    mmu_unmap_page(first, CODE);
    assert(mmu_map_page(first, CODE, PHYS, USER | R | X) && flushed_pages == 0);
    mmu_switch_space(first);
    mmu_unmap_page(first, CODE);
    assert(flushed_pages == 1 && faults(CODE, READ) && reaches(STACK, READ, PHYS + PAGE_SIZE));
    assert(mmu_map_page(first, CODE, PHYS, USER | R | X) && flushed_pages == 2);
    mmu_flush_page(CODE);
    assert(flushed_pages == 3);

    /* Destroying a space frees its tables and leaves the kernel's alone. */
    mmu_switch_space(kernel);
    mmu_destroy_address_space(first, kernel);
    mmu_destroy_address_space(second, kernel);
    mmu_destroy_address_space(kernel, kernel);
    mmu_destroy_address_space(0, kernel);
    assert(allocated == before && reaches(0x00100000, WRITE, 0x00100000) && reaches(LAPIC, WRITE, LAPIC));
}

static void test_out_of_frames(void) {
    unsigned before = allocated;
    for (frames_left = 0; frames_left < 2; frames_left++) {
        unsigned had = frames_left;
        assert(!mmu_create_address_space(kernel) && allocated == before);
        frames_left = had;
    }
    uint64_t task = mmu_create_address_space(kernel);
    assert(task && !frames_left && !mmu_map_page(task, CODE, PHYS, USER | R));
    assert(mmu_virt_to_phys(task, CODE) == 0);
    frames_left = 1000;
    assert(mmu_map_page(task, CODE, PHYS, USER | R));
    mmu_destroy_address_space(task, kernel);
    assert(allocated == before);
}

int main(void) {
    boot();
    test_kernel_space();
    test_device_registers();
    test_task_space();
    test_out_of_frames();
    puts("32-bit PC page table tests passed");
    return 0;
}
