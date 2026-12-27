#include "mmu.h"
#include "cr3.h"
#include "pmm.h"

#define PTE_PRESENT   (1ULL << 0)
#define PTE_WRITABLE  (1ULL << 1)
#define PTE_USER      (1ULL << 2)
#define PTE_PWT       (1ULL << 3)
#define PTE_PCD       (1ULL << 4)
#define PTE_HUGE      (1ULL << 7)
#define PTE_NX        (1ULL << 63)
#define PTE_ADDR_MASK 0x000FFFFFFFFFF000ULL

static inline uint64_t *phys_to_table(uint64_t phys_addr) {
    return (uint64_t *)(uintptr_t)(phys_addr & PTE_ADDR_MASK);
}

static void zero_page(uint64_t phys_addr) {
    volatile uint64_t *p = (volatile uint64_t *)(uintptr_t)phys_addr;
    for (int i = 0; i < 512; i++) {
        p[i] = 0;
    }
}

static uint64_t translate_flags(uint64_t map_flags) {
    uint64_t pte = PTE_PRESENT;
    if (map_flags & MMU_MAP_WRITE)   pte |= PTE_WRITABLE;
    if (map_flags & MMU_MAP_USER)    pte |= PTE_USER;
    if (!(map_flags & MMU_MAP_EXEC)) pte |= PTE_NX;
    if (map_flags & MMU_MAP_NOCACHE) pte |= (PTE_PWT | PTE_PCD);
    return pte;
}

static uint64_t *get_next_level(uint64_t *table, size_t index, uint64_t parent_pte_flags, bool create) {
    uint64_t entry = table[index];

    if (entry & PTE_PRESENT) {
        if ((parent_pte_flags & PTE_USER) && !(entry & PTE_USER)) {
            table[index] = entry | PTE_USER;
        }
        return phys_to_table(entry);
    }

    if (!create) {
        return 0;
    }

    uint64_t new_frame = pmm_alloc_frame();
    if (new_frame == 0) {
        return 0;
    }

    zero_page(new_frame);
    table[index] = new_frame | PTE_PRESENT | PTE_WRITABLE | (parent_pte_flags & PTE_USER);
    return phys_to_table(new_frame);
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

bool mmu_map_page(uint64_t root_phys, uint64_t virt_addr, uint64_t phys_addr, uint64_t map_flags) {
    uint64_t pte_flags = translate_flags(map_flags);

    size_t pml4_idx = (virt_addr >> 39) & 0x1FF;
    size_t pdpt_idx = (virt_addr >> 30) & 0x1FF;
    size_t pd_idx   = (virt_addr >> 21) & 0x1FF;
    size_t pt_idx   = (virt_addr >> 12) & 0x1FF;

    uint64_t *pml4 = phys_to_table(root_phys);
    uint64_t *pdpt = get_next_level(pml4, pml4_idx, pte_flags, true);
    if (!pdpt) return false;

    uint64_t *pd = get_next_level(pdpt, pdpt_idx, pte_flags, true);
    if (!pd) return false;

    if (pd[pd_idx] & PTE_HUGE) {
        return false;
    }

    uint64_t *pt = get_next_level(pd, pd_idx, pte_flags, true);
    if (!pt) return false;

    if (pt[pt_idx] & PTE_PRESENT) {
        return false;
    }

    pt[pt_idx] = (phys_addr & PTE_ADDR_MASK) | pte_flags;

    if (arch_read_cr3() == (root_phys & PTE_ADDR_MASK)) {
        arch_invlpg(virt_addr);
    }
    return true;
}

void mmu_unmap_page(uint64_t root_phys, uint64_t virt_addr) {
    size_t pml4_idx = (virt_addr >> 39) & 0x1FF;
    size_t pdpt_idx = (virt_addr >> 30) & 0x1FF;
    size_t pd_idx   = (virt_addr >> 21) & 0x1FF;
    size_t pt_idx   = (virt_addr >> 12) & 0x1FF;

    uint64_t *pml4 = phys_to_table(root_phys);
    uint64_t *pdpt = get_next_level(pml4, pml4_idx, 0, false);
    if (!pdpt) return;

    uint64_t *pd = get_next_level(pdpt, pdpt_idx, 0, false);
    if (!pd || (pd[pd_idx] & PTE_HUGE)) return;

    uint64_t *pt = get_next_level(pd, pd_idx, 0, false);
    if (!pt) return;

    pt[pt_idx] = 0;

    if (arch_read_cr3() == (root_phys & PTE_ADDR_MASK)) {
        arch_invlpg(virt_addr);
    }
}

uint64_t mmu_virt_to_phys(uint64_t root_phys, uint64_t virt_addr) {
    size_t pml4_idx = (virt_addr >> 39) & 0x1FF;
    size_t pdpt_idx = (virt_addr >> 30) & 0x1FF;
    size_t pd_idx   = (virt_addr >> 21) & 0x1FF;
    size_t pt_idx   = (virt_addr >> 12) & 0x1FF;

    uint64_t *pml4 = phys_to_table(root_phys);
    uint64_t *pdpt = get_next_level(pml4, pml4_idx, 0, false);
    if (!pdpt) return 0;

    uint64_t *pd = get_next_level(pdpt, pdpt_idx, 0, false);
    if (!pd) return 0;

    if (pd[pd_idx] & PTE_HUGE) {
        return (pd[pd_idx] & 0x000FFFFFFFE00000ULL) | (virt_addr & 0x1FFFFFULL);
    }

    uint64_t *pt = get_next_level(pd, pd_idx, 0, false);
    if (!pt || !(pt[pt_idx] & PTE_PRESENT)) return 0;

    return (pt[pt_idx] & PTE_ADDR_MASK) | (virt_addr & 0xFFFULL);
}

bool mmu_check_user_page(uint64_t root_phys, uint64_t virt_addr, bool require_write) {
    size_t pml4_idx = (virt_addr >> 39) & 0x1FF;
    size_t pdpt_idx = (virt_addr >> 30) & 0x1FF;
    size_t pd_idx   = (virt_addr >> 21) & 0x1FF;
    size_t pt_idx   = (virt_addr >> 12) & 0x1FF;

    uint64_t req = PTE_PRESENT | PTE_USER | (require_write ? PTE_WRITABLE : 0ULL);

    uint64_t *pml4 = phys_to_table(root_phys);
    uint64_t pml4e = pml4[pml4_idx];
    if ((pml4e & req) != req) return false;

    uint64_t *pdpt = phys_to_table(pml4e);
    uint64_t pdpte = pdpt[pdpt_idx];
    if ((pdpte & req) != req || (pdpte & PTE_HUGE)) return false;

    uint64_t *pd = phys_to_table(pdpte);
    uint64_t pde = pd[pd_idx];
    if ((pde & req) != req || (pde & PTE_HUGE)) return false;

    uint64_t *pt = phys_to_table(pde);
    uint64_t pte = pt[pt_idx];
    if ((pte & req) != req) return false;

    return true;
}

uint64_t mmu_create_address_space(uint64_t kernel_root_phys) {
    uint64_t new_pml4 = pmm_alloc_frame();
    if (new_pml4 == 0) return 0;

    uint64_t new_pdpt = pmm_alloc_frame();
    if (new_pdpt == 0) {
        pmm_free_frame(new_pml4);
        return 0;
    }

    zero_page(new_pml4);
    zero_page(new_pdpt);

    uint64_t *k_pml4 = phys_to_table(kernel_root_phys);
    uint64_t *k_pdpt = phys_to_table(k_pml4[0]);
    uint64_t *u_pdpt = phys_to_table(new_pdpt);

    for (size_t i = 0; i < 512; i++) {
        u_pdpt[i] = k_pdpt[i];
    }

    uint64_t *u_pml4 = phys_to_table(new_pml4);
    u_pml4[0] = new_pdpt | PTE_PRESENT | PTE_WRITABLE;
    for (size_t i = 256; i < 512; i++) {
        u_pml4[i] = k_pml4[i];
    }

    return new_pml4;
}

/* Do two entries point at the same next-level table? The CPU sets the accessed bit in
 * each address space's copy on its own, so the raw entries can differ. */
static bool same_table(uint64_t entry, uint64_t other) {
    return (entry & PTE_ADDR_MASK) == (other & PTE_ADDR_MASK);
}

void mmu_destroy_address_space(uint64_t target_root_phys, uint64_t kernel_root_phys) {
    uint64_t pml4_phys  = target_root_phys & PTE_ADDR_MASK;
    uint64_t kpml4_phys = kernel_root_phys & PTE_ADDR_MASK;
    if (pml4_phys == 0 || pml4_phys == kpml4_phys) return;

    uint64_t *pml4  = phys_to_table(pml4_phys);
    uint64_t *kpml4 = phys_to_table(kpml4_phys);

    uint64_t k_pdpt_phys = kpml4[0] & PTE_ADDR_MASK;
    uint64_t *k_pdpt     = k_pdpt_phys ? phys_to_table(k_pdpt_phys) : 0;

    for (size_t i4 = 0; i4 < 512; i4++) {
        if (!(pml4[i4] & PTE_PRESENT)) continue;
        if (i4 >= 256 && same_table(pml4[i4], kpml4[i4])) continue;
        uint64_t pdpt_phys = pml4[i4] & PTE_ADDR_MASK;

        if (i4 == 0 && pdpt_phys == k_pdpt_phys) continue;

        uint64_t *pdpt = phys_to_table(pdpt_phys);
        for (size_t i3 = 0; i3 < 512; i3++) {
            if (!(pdpt[i3] & PTE_PRESENT) || (pdpt[i3] & PTE_HUGE)) continue;
            if (i4 == 0 && k_pdpt && same_table(pdpt[i3], k_pdpt[i3])) continue;
            uint64_t pd_phys = pdpt[i3] & PTE_ADDR_MASK;

            uint64_t *pd = phys_to_table(pd_phys);
            for (size_t i2 = 0; i2 < 512; i2++) {
                if (!(pd[i2] & PTE_PRESENT) || (pd[i2] & PTE_HUGE)) continue;
                uint64_t pt_phys = pd[i2] & PTE_ADDR_MASK;
                pmm_free_frame(pt_phys);
            }
            pmm_free_frame(pd_phys);
        }
        pmm_free_frame(pdpt_phys);
    }

    pmm_free_frame(pml4_phys);
}
