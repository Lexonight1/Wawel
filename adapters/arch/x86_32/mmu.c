#include "mmu.h"
#include "cr3.h"
#include "exo_config.h"
#include "pmm.h"
#include "user_abi.h"

/* Page tables of a PC in 32-bit mode, of the kind called PAE (Intel SDM, volume 3, "PAE
 * Paging"): entries of 64 bits, because the plain kind's 32 have no bit that says "not
 * executable".
 *
 * The root has four entries, a gigabyte each. The second gigabyte is the running task's
 * and the other three are the kernel's: RAM at its own addresses, which the boot loader
 * maps with pages of 2 MiB; the registers it maps for itself (size_arch.h); and the
 * registers that lie at the top of the 4 GiB. The boot loader makes a directory for each
 * of the kernel's three, and every address space names those same three, so what the
 * kernel maps in one it has mapped in all.
 *
 * The CPU reads the root's entries once, when CR3 is loaded, and not again: so all four
 * of a root are made with it and none ever changes. */
#define PTE_PRESENT   (1ULL << 0)
#define PTE_WRITABLE  (1ULL << 1)
#define PTE_USER      (1ULL << 2)
#define PTE_PWT       (1ULL << 3)
#define PTE_PCD       (1ULL << 4)
#define PTE_HUGE      (1ULL << 7)
#define PTE_NX        (1ULL << 63)
#define PTE_ADDR_MASK 0x000FFFFFFFFFF000ULL

#define GIGABYTE     0x40000000ULL
#define VIRT_LIMIT   (4 * GIGABYTE)
#define ROOT_ENTRIES 4
#define ENTRIES      512 /* in every table under the root */
#define HUGE_BYTES   0x200000ULL

#define USER_GIGABYTE 1 /* the root's entry for user addresses */
_Static_assert(USER_CODE_BASE == USER_GIGABYTE * GIGABYTE && ARCH_USER_VADDR_MAX == 2 * GIGABYTE,
               "user addresses are one gigabyte, the second");

static uint64_t *table_at(uint64_t entry) {
    return (uint64_t *)(uintptr_t)(entry & PTE_ADDR_MASK);
}

/* A frame to be a table, with nothing in it; 0 if there is none left. */
static uint64_t new_table(void) {
    uint64_t frame = pmm_alloc_frame();
    for (size_t i = 0; frame && i < ENTRIES; i++) table_at(frame)[i] = 0;
    return frame;
}

static bool is_user(uint64_t virt_addr) {
    return virt_addr / GIGABYTE == USER_GIGABYTE;
}

/* The directory entry an address goes through: what covers 2 MiB. 0 if the root has no
 * directory there, as the kernel's has none for user addresses. */
static uint64_t *directory_entry(uint64_t root_phys, uint64_t virt_addr) {
    if (virt_addr >= VIRT_LIMIT) return 0;
    uint64_t directory = table_at(root_phys)[virt_addr / GIGABYTE];
    return directory & PTE_PRESENT ? &table_at(directory)[(virt_addr / HUGE_BYTES) % ENTRIES] : 0;
}

/* The entry of the 4 KiB page at an address, its table made first if `create`. 0 if there
 * is none, if a larger page covers the address, or if no frame is left. */
static uint64_t *page_entry(uint64_t root_phys, uint64_t virt_addr, bool create) {
    uint64_t *directory = directory_entry(root_phys, virt_addr);
    if (!directory || (*directory & PTE_HUGE)) return 0;
    if (!(*directory & PTE_PRESENT)) {
        uint64_t frame = create ? new_table() : 0;
        if (!frame) return 0;
        *directory = frame | PTE_PRESENT | PTE_WRITABLE | (is_user(virt_addr) ? PTE_USER : 0);
    }
    return &table_at(*directory)[(virt_addr / PAGE_SIZE) % ENTRIES];
}

uint64_t mmu_current_space(void) {
    return arch_read_cr3();
}

void mmu_switch_space(uint64_t root_phys) {
    arch_write_cr3(root_phys);
}

void mmu_flush_page(uint64_t virt_addr) {
    arch_invlpg(virt_addr);
}

static uint64_t entry_bits(uint64_t map_flags) {
    uint64_t bits = PTE_PRESENT;
    if (map_flags & MMU_MAP_WRITE)   bits |= PTE_WRITABLE;
    if (map_flags & MMU_MAP_USER)    bits |= PTE_USER;
    if (!(map_flags & MMU_MAP_EXEC)) bits |= PTE_NX;
    if (map_flags & MMU_MAP_NOCACHE) bits |= PTE_PWT | PTE_PCD;
    return bits;
}

bool mmu_map_page(uint64_t root_phys, uint64_t virt_addr, uint64_t phys_addr, uint64_t map_flags) {
    /* A page for user mode lies among the user addresses and no other does: the kernel's
     * tables are every task's. */
    if (is_user(virt_addr) != ((map_flags & MMU_MAP_USER) != 0)) return false;
    uint64_t *entry = page_entry(root_phys, virt_addr, true);
    if (!entry || (*entry & PTE_PRESENT)) return false;
    *entry = (phys_addr & PTE_ADDR_MASK) | entry_bits(map_flags);
    if (arch_read_cr3() == root_phys) arch_invlpg(virt_addr);
    return true;
}

void mmu_unmap_page(uint64_t root_phys, uint64_t virt_addr) {
    uint64_t *entry = page_entry(root_phys, virt_addr, false);
    if (!entry) return;
    *entry = 0;
    if (arch_read_cr3() == root_phys) arch_invlpg(virt_addr);
}

uint64_t mmu_virt_to_phys(uint64_t root_phys, uint64_t virt_addr) {
    const uint64_t *directory = directory_entry(root_phys, virt_addr);
    if (directory && (*directory & PTE_PRESENT) && (*directory & PTE_HUGE))
        return (*directory & PTE_ADDR_MASK & ~(HUGE_BYTES - 1)) | (virt_addr & (HUGE_BYTES - 1));
    const uint64_t *entry = page_entry(root_phys, virt_addr, false);
    if (!entry || !(*entry & PTE_PRESENT)) return 0;
    return (*entry & PTE_ADDR_MASK) | (virt_addr & (PAGE_SIZE - 1));
}

bool mmu_check_user_page(uint64_t root_phys, uint64_t virt_addr, bool require_write) {
    const uint64_t needed = PTE_PRESENT | PTE_USER | (require_write ? PTE_WRITABLE : 0);
    const uint64_t *entry = is_user(virt_addr) ? page_entry(root_phys, virt_addr, false) : 0;
    return entry && (*entry & needed) == needed;
}

uint64_t mmu_create_address_space(uint64_t kernel_root_phys) {
    uint64_t root = new_table();
    if (!root) return 0;
    uint64_t directory = new_table();
    if (!directory) {
        pmm_free_frame(root);
        return 0;
    }
    for (size_t i = 0; i < ROOT_ENTRIES; i++) table_at(root)[i] = table_at(kernel_root_phys)[i];
    /* An entry of the root says only that it is there: every other bit must be 0. */
    table_at(root)[USER_GIGABYTE] = directory | PTE_PRESENT;
    return root;
}

void mmu_destroy_address_space(uint64_t target_root_phys, uint64_t kernel_root_phys) {
    if (!target_root_phys || target_root_phys == kernel_root_phys) return;
    /* The task's own directory and the tables under it. The other three are the kernel's. */
    uint64_t directory = table_at(target_root_phys)[USER_GIGABYTE];
    for (size_t i = 0; i < ENTRIES; i++)
        if (table_at(directory)[i] & PTE_PRESENT) pmm_free_frame(table_at(directory)[i] & PTE_ADDR_MASK);
    pmm_free_frame(directory & PTE_ADDR_MASK);
    pmm_free_frame(target_root_phys);
}
