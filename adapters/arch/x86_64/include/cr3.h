#ifndef _ARCH_X86_64_CR3_H_
#define _ARCH_X86_64_CR3_H_

#include <stdint.h>

/* The three instructions mmu.c needs: read and load the page-table root, and drop one
 * page from the TLB. tests/mmu_host_stubs.h replaces them for the host test. */
static inline uint64_t arch_read_cr3(void) {
    uint64_t cr3;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(cr3));
    return cr3;
}

static inline void arch_write_cr3(uint64_t pml4_phys) {
    __asm__ volatile ("mov %0, %%cr3" : : "r"(pml4_phys) : "memory");
}

static inline void arch_invlpg(uint64_t virt_addr) {
    __asm__ volatile ("invlpg (%0)" : : "r"(virt_addr) : "memory");
}

#endif /* !_ARCH_X86_64_CR3_H_ */
