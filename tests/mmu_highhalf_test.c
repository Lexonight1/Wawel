#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "mmu.h"
#include "mm/pmm.h"

static unsigned allocated;

uint64_t pmm_alloc_frame(void) {
    void *frame = aligned_alloc(PAGE_SIZE, PAGE_SIZE);
    assert(frame);
    memset(frame, 0, PAGE_SIZE);
    allocated++;
    return (uint64_t)(uintptr_t)frame;
}

void pmm_free_frame(uint64_t frame) {
    assert(frame && allocated);
    allocated--;
    free((void *)(uintptr_t)frame);
}

int main(void) {
    const uint64_t mmio = 0xFFFF800001000000ULL;
    const uint64_t user_addr = 0x40000000ULL;
    uint64_t kernel = pmm_alloc_frame();
    uint64_t kernel_pdpt = pmm_alloc_frame();
    ((uint64_t *)(uintptr_t)kernel)[0] = kernel_pdpt | 3;
    assert(mmu_map_page(kernel, mmio, 0xF0000000, MMU_MAP_READ | MMU_MAP_WRITE |
                       MMU_MAP_NOCACHE));
    uint64_t first = mmu_create_address_space(kernel);
    uint64_t second = mmu_create_address_space(kernel);
    assert(first && second);
    assert(mmu_virt_to_phys(first, mmio) == 0xF0000000);
    assert(mmu_virt_to_phys(second, mmio) == 0xF0000000);
    assert(!mmu_check_user_page(first, mmio, false));
    uint64_t user_frame = pmm_alloc_frame();
    assert(mmu_map_page(first, user_addr, user_frame,
                        MMU_MAP_READ | MMU_MAP_WRITE | MMU_MAP_USER));
    assert(mmu_check_user_page(first, user_addr, true));
    assert(!mmu_check_user_page(second, user_addr, false));
    mmu_destroy_address_space(first, kernel);
    assert(mmu_virt_to_phys(kernel, mmio) == 0xF0000000);
    assert(mmu_virt_to_phys(second, mmio) == 0xF0000000);
    mmu_destroy_address_space(second, kernel);
    pmm_free_frame(user_frame);

    /* The CPU sets the accessed bit separately in each address space's copy of an entry
     * that points at a shared kernel table. A space whose copy differs from the kernel's
     * only in that bit still does not own the table, in either half. */
    const uint64_t low = 0x200000ULL, accessed = 1ULL << 5;
    assert(mmu_map_page(kernel, low, 0x300000, MMU_MAP_READ | MMU_MAP_WRITE));
    unsigned kernel_frames = allocated;
    uint64_t third = mmu_create_address_space(kernel);
    assert(third);
    uint64_t *third_pml4 = (uint64_t *)(uintptr_t)third;
    third_pml4[256] |= accessed;
    ((uint64_t *)(uintptr_t)(third_pml4[0] & ~0xFFFULL))[0] |= accessed;
    mmu_destroy_address_space(third, kernel);
    assert(allocated == kernel_frames);
    assert(mmu_virt_to_phys(kernel, mmio) == 0xF0000000);
    assert(mmu_virt_to_phys(kernel, low) == 0x300000);
    /* The other way round: the kernel's copy has the bit, the task's does not. */
    ((uint64_t *)(uintptr_t)kernel)[256] |= accessed;
    ((uint64_t *)(uintptr_t)kernel_pdpt)[0] |= accessed;
    uint64_t fourth = mmu_create_address_space(kernel);
    assert(fourth);
    uint64_t *fourth_pml4 = (uint64_t *)(uintptr_t)fourth;
    fourth_pml4[256] &= ~accessed;
    ((uint64_t *)(uintptr_t)(fourth_pml4[0] & ~0xFFFULL))[0] &= ~accessed;
    mmu_destroy_address_space(fourth, kernel);
    assert(allocated == kernel_frames);

    uint64_t *pml4 = (uint64_t *)(uintptr_t)kernel;
    uint64_t high_pdpt = pml4[256] & ~0xFFFULL;
    uint64_t *pdpt = (uint64_t *)(uintptr_t)high_pdpt;
    uint64_t pd = pdpt[0] & ~0xFFFULL;
    uint64_t *pd_entries = (uint64_t *)(uintptr_t)pd;
    uint64_t pt = pd_entries[8] & ~0xFFFULL;
    pmm_free_frame(pt);
    pmm_free_frame(pd);
    pmm_free_frame(high_pdpt);
    uint64_t low_pd = ((uint64_t *)(uintptr_t)kernel_pdpt)[0] & ~0xFFFULL;
    pmm_free_frame(((uint64_t *)(uintptr_t)low_pd)[1] & ~0xFFFULL);
    pmm_free_frame(low_pd);
    pmm_free_frame(kernel_pdpt);
    pmm_free_frame(kernel);
    assert(allocated == 0);
    return 0;
}
