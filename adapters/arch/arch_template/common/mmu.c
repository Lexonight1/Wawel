#include "mmu.h"
#include "memory_map.h"
#include "paging.h"
#include "pmm.h"

/* newcpu page tables. What must hold on every machine:
 *
 *   - a user page is readable whatever flags it was asked for (a task's code is mapped as
 *     "user, execute"), and never executable by the kernel where the CPU can say so;
 *   - the kernel maps the whole RAM window and the devices in every address space, where
 *     user mode cannot reach them, and a device's registers uncached (MMU_MAP_NOCACHE);
 *   - a CPU that leaves it to the kernel to mark a page used or written has every page born
 *     so, since this kernel tracks neither;
 *   - a change to the space in use is made visible to this CPU at once. No other CPU has a
 *     task's space loaded while it changes. */

void newcpu_kernel_root_init(page_entry_t *root, uint64_t ram_end) {
#error "blank"
}

uint64_t mmu_current_space(void) {
#error "blank"
    return 0;
}

void mmu_switch_space(uint64_t root_phys) {
#error "blank: nothing the CPU remembers of the space before may outlive this"
}

void mmu_flush_page(uint64_t virt_addr) {
#error "blank"
}

/* False, with nothing changed, if something is mapped there, the address is beyond what the
 * tables reach, or no frame is left for a table. */
bool mmu_map_page(uint64_t root_phys, uint64_t virt_addr, uint64_t phys_addr, uint64_t map_flags) {
#error "blank"
    return false;
}

void mmu_unmap_page(uint64_t root_phys, uint64_t virt_addr) {
#error "blank"
}

/* 0 if nothing is mapped there. */
uint64_t mmu_virt_to_phys(uint64_t root_phys, uint64_t virt_addr) {
#error "blank"
    return 0;
}

/* May a task reach the page, and write it if `require_write`? */
bool mmu_check_user_page(uint64_t root_phys, uint64_t virt_addr, bool require_write) {
#error "blank"
    return false;
}

/* A new root: the kernel's part shared, the user addresses empty. 0 if no frame is left. */
uint64_t mmu_create_address_space(uint64_t kernel_root_phys) {
#error "blank"
    return 0;
}

/* Frees the tables of the user addresses and the root, and no page a task had mapped: those
 * are its capabilities'. Whether a table is the kernel's is told by where the two entries
 * point, never by comparing them whole: the CPU may mark one copy as used and not the other. */
void mmu_destroy_address_space(uint64_t target_root_phys, uint64_t kernel_root_phys) {
    if (!target_root_phys || target_root_phys == kernel_root_phys) return;
#error "blank"
}
