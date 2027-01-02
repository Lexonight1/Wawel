#include "mmu.h"
#include "memory_map.h"
#include "paging.h"
#include "pmm.h"
#include "satp.h"

/* RISC-V page tables, Sv39 on a 64-bit CPU and Sv32 on a 32-bit one: levels of tables, one
 * frame each, 4 KiB pages. An entry with none of R, W, X points at the next table; one
 * with any of them is a leaf, at any level. The two differ in how many levels there are
 * and how wide an entry is (size_arch.h); what an entry says is in the same bits.
 *
 * The kernel's own root maps the devices and RAM with leaves of the root's own, which are
 * the largest pages there are (riscv_kernel_root_init()); a task's root shares those and
 * adds the gigabyte of user addresses between them, in 4 KiB pages. */
#define PTE_V (1ULL << 0)
#define PTE_R (1ULL << 1)
#define PTE_W (1ULL << 2)
#define PTE_X (1ULL << 3)
#define PTE_U (1ULL << 4)
#define PTE_G (1ULL << 5)   /* the same in every address space */
#define PTE_A (1ULL << 6)
#define PTE_D (1ULL << 7)
#define PTE_LEAF (PTE_R | PTE_W | PTE_X)
#define PTE_PPN_SHIFT 10
#define SATP_PPN_MASK ((1ULL << PT_PPN_BITS) - 1)
#define PTE_PPN_MASK  (SATP_PPN_MASK << PTE_PPN_SHIFT)

#define ROOT       (PT_LEVELS - 1)                                  /* the level of the root table */
#define PAGE_AT(level) (1ULL << (PAGE_SHIFT + PT_INDEX_BITS * (level))) /* what a leaf of it maps */
#define GIGABYTE   0x40000000ULL

_Static_assert(sizeof(page_entry_t) * PT_ENTRIES == PAGE_SIZE, "a table is one frame");

static uint64_t entry_phys(page_entry_t entry) {
    return ((uint64_t)entry & PTE_PPN_MASK) >> PTE_PPN_SHIFT << PAGE_SHIFT;
}

static page_entry_t entry_for(uint64_t phys, uint64_t bits) {
    return phys >> PAGE_SHIFT << PTE_PPN_SHIFT | bits;
}

static page_entry_t *table_at(uint64_t phys) {
    return arch_phys_ptr(phys);
}

/* Index into the table of `level` (0 maps single pages) for a virtual address. */
static unsigned index_at(uint64_t virt_addr, unsigned level) {
    return (virt_addr >> (PAGE_SHIFT + PT_INDEX_BITS * level)) & (PT_ENTRIES - 1);
}

/* A CPU without the Svadu extension faults on a leaf whose accessed bit is clear, or
 * whose dirty bit is clear on a write, and expects the kernel to set them. This kernel
 * tracks neither, so every leaf is born accessed, and dirty if writable. */
static uint64_t leaf_bits(uint64_t map_flags) {
    /* Every mapping is readable, whether or not MMU_MAP_READ was said: shared code maps
     * a task's code with "user, execute" alone, as a PC needs no more, and an entry with
     * none of R, W, X is not a page here at all but a pointer to another table. */
    uint64_t bits = PTE_V | PTE_A | PTE_R;
    if (map_flags & MMU_MAP_WRITE) bits |= PTE_W | PTE_D;
    if (map_flags & MMU_MAP_EXEC)  bits |= PTE_X;
    if (map_flags & MMU_MAP_USER)  bits |= PTE_U;
    /* MMU_MAP_NOCACHE has no bit here: whether memory is cached is a property of the
     * physical address on RISC-V, and device memory is not. */
    return bits;
}

/* The table an entry points at, made first if `create`. 0 if there is none, if the
 * entry is a leaf (a larger page already covers the address), or if no frame is left. */
static page_entry_t *next_table(page_entry_t *table, unsigned index, bool create) {
    page_entry_t entry = table[index];
    if (entry & PTE_V) return entry & PTE_LEAF ? 0 : table_at(entry_phys(entry));
    if (!create) return 0;

    uint64_t frame = pmm_alloc_frame();
    if (!frame) return 0;
    page_entry_t *next = table_at(frame);
    for (unsigned i = 0; i < PT_ENTRIES; i++) next[i] = 0;
    table[index] = entry_for(frame, PTE_V);
    return next;
}

/* The leaf entry that maps virt_addr, at whatever level, and the size of the page it
 * maps; 0 if nothing does. */
static const page_entry_t *find_leaf(uint64_t root_phys, uint64_t virt_addr, uint64_t *page_size) {
    if (virt_addr >= VIRT_LIMIT) return 0;
    const page_entry_t *table = table_at(root_phys);
    for (unsigned level = ROOT;; level--) {
        const page_entry_t *entry = &table[index_at(virt_addr, level)];
        if (!(*entry & PTE_V)) return 0;
        if (*entry & PTE_LEAF) {
            *page_size = PAGE_AT(level);
            return entry;
        }
        if (level == 0) return 0;
        table = table_at(entry_phys(*entry));
    }
}

void riscv_kernel_root_init(page_entry_t *root, uint64_t ram_end) {
    for (unsigned i = 0; i < PT_ENTRIES; i++) root[i] = 0;
    /* The machine's devices, below the user addresses: read and write, never execute. */
    for (uint64_t base = 0; base < USER_CODE_BASE; base += PAGE_AT(ROOT))
        root[index_at(base, ROOT)] = entry_for(base, leaf_bits(MMU_MAP_READ | MMU_MAP_WRITE) | PTE_G);
    /* RAM, where the kernel runs at the addresses it was loaded at: every page of
     * this size that holds any, as far as this paging mode reaches. */
    if (ram_end > VIRT_LIMIT) ram_end = VIRT_LIMIT;
    for (uint64_t base = ARCH_RAM_BASE; base < ram_end; base += PAGE_AT(ROOT))
        root[index_at(base, ROOT)] = entry_for(
            base, leaf_bits(MMU_MAP_READ | MMU_MAP_WRITE | MMU_MAP_EXEC) | PTE_G);
#ifdef EXO_RAM_ALIAS_TEST
    /* The devices and all of RAM a second time, RISCV_RAM_ALIAS further up: where
     * arch_phys_ptr() points in this build. Then RAM at its own addresses goes, but for
     * the 2 MiB pages the kernel's image lies in, which it runs from. */
    extern uint8_t _kernel_start[], _kernel_end[];
    static page_entry_t image_table[PT_ENTRIES] __attribute__((aligned(4096)));
    const uint64_t two_mib = 1ULL << (PAGE_SHIFT + 9);
    root[index_at(RISCV_RAM_ALIAS, ROOT)] = root[0];
    for (uint64_t base = ARCH_RAM_BASE; base < ram_end; base += GIGABYTE) {
        root[index_at(base + RISCV_RAM_ALIAS, ROOT)] =
            entry_for(base, leaf_bits(MMU_MAP_READ | MMU_MAP_WRITE) | PTE_G);
        root[index_at(base, ROOT)] = 0;
    }
    for (unsigned i = 0; i < PT_ENTRIES; i++) image_table[i] = 0;
    for (uint64_t page = (uint64_t)(uintptr_t)_kernel_start & ~(two_mib - 1);
         page < (uint64_t)(uintptr_t)_kernel_end; page += two_mib)
        image_table[index_at(page, 1)] = entry_for(
            page, leaf_bits(MMU_MAP_READ | MMU_MAP_WRITE | MMU_MAP_EXEC) | PTE_G);
    root[index_at((uint64_t)(uintptr_t)_kernel_start, ROOT)] =
        entry_for((uint64_t)(uintptr_t)image_table, PTE_V);
#endif
}
_Static_assert(ARCH_RAM_BASE % PAGE_AT(ROOT) == 0 && ARCH_RAM_LIMIT % PAGE_AT(ROOT) == 0,
               "the RAM window is mapped in whole pages of the root's size");
_Static_assert(USER_CODE_BASE == GIGABYTE && ARCH_USER_VADDR_MAX == 2 * GIGABYTE,
               "user addresses are one gigabyte, and root entries of their own");

uint64_t mmu_current_space(void) {
    return (arch_read_satp() & SATP_PPN_MASK) << PAGE_SHIFT;
}

void mmu_switch_space(uint64_t root_phys) {
    arch_write_satp(SATP_MODE | root_phys >> PAGE_SHIFT);
}

void mmu_flush_page(uint64_t virt_addr) {
    arch_flush_page(virt_addr);
}

bool mmu_map_page(uint64_t root_phys, uint64_t virt_addr, uint64_t phys_addr, uint64_t map_flags) {
    if (virt_addr >= VIRT_LIMIT) return false;
    page_entry_t *table = table_at(root_phys);
    for (unsigned level = ROOT; level > 0; level--) {
        table = next_table(table, index_at(virt_addr, level), true);
        if (!table) return false;
    }
    page_entry_t *entry = &table[index_at(virt_addr, 0)];
    if (*entry & PTE_V) return false;
    *entry = entry_for(phys_addr, leaf_bits(map_flags));
    if (mmu_current_space() == root_phys) arch_flush_page(virt_addr);
    return true;
}

void mmu_unmap_page(uint64_t root_phys, uint64_t virt_addr) {
    if (virt_addr >= VIRT_LIMIT) return;
    page_entry_t *table = table_at(root_phys);
    for (unsigned level = ROOT; level > 0; level--) {
        table = next_table(table, index_at(virt_addr, level), false);
        if (!table) return;
    }
    table[index_at(virt_addr, 0)] = 0;
    if (mmu_current_space() == root_phys) arch_flush_page(virt_addr);
}

uint64_t mmu_virt_to_phys(uint64_t root_phys, uint64_t virt_addr) {
    uint64_t page_size;
    const page_entry_t *leaf = find_leaf(root_phys, virt_addr, &page_size);
    return leaf ? (entry_phys(*leaf) & ~(page_size - 1)) | (virt_addr & (page_size - 1)) : 0;
}

bool mmu_check_user_page(uint64_t root_phys, uint64_t virt_addr, bool require_write) {
    uint64_t page_size;
    const page_entry_t *leaf = find_leaf(root_phys, virt_addr, &page_size);
    uint64_t needed = PTE_U | PTE_R | (require_write ? PTE_W : 0);
    return leaf && (*leaf & needed) == needed;
}

/* Does root entry `index` belong to the gigabyte of user addresses? */
static bool user_entry(unsigned index) {
    return index >= index_at(USER_CODE_BASE, ROOT) && index < index_at(ARCH_USER_VADDR_MAX, ROOT);
}

uint64_t mmu_create_address_space(uint64_t kernel_root_phys) {
    uint64_t root_phys = pmm_alloc_frame();
    if (!root_phys) return 0;
    const page_entry_t *kernel_root = table_at(kernel_root_phys);
    page_entry_t *root = table_at(root_phys);
    for (unsigned i = 0; i < PT_ENTRIES; i++) root[i] = user_entry(i) ? 0 : kernel_root[i];
    return root_phys;
}

/* Is this entry of a task's root the kernel's own? The CPU may set the accessed bit in
 * one copy of an entry and not the other, so what is compared is where they point. */
static bool kernel_owns(page_entry_t entry, page_entry_t kernel_entry) {
    return (kernel_entry & PTE_V) && entry_phys(entry) == entry_phys(kernel_entry);
}

void mmu_destroy_address_space(uint64_t target_root_phys, uint64_t kernel_root_phys) {
    if (!target_root_phys || target_root_phys == kernel_root_phys) return;
    const page_entry_t *root = table_at(target_root_phys);
    const page_entry_t *kernel_root = table_at(kernel_root_phys);

    for (unsigned i = 0; i < PT_ENTRIES; i++) {
        /* A leaf holds no table; an entry copied from the kernel holds the kernel's. */
        if (!(root[i] & PTE_V) || (root[i] & PTE_LEAF) || kernel_owns(root[i], kernel_root[i]))
            continue;
        /* With three levels the table under the root holds tables itself. */
        const page_entry_t *middle = table_at(entry_phys(root[i]));
        for (unsigned j = 0; PT_LEVELS == 3 && j < PT_ENTRIES; j++)
            if ((middle[j] & PTE_V) && !(middle[j] & PTE_LEAF)) pmm_free_frame(entry_phys(middle[j]));
        pmm_free_frame(entry_phys(root[i]));
    }
    pmm_free_frame(target_root_phys);
}
