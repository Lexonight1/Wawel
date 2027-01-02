#ifndef _ARCH_RISCV_COMMON_SATP_H_
#define _ARCH_RISCV_COMMON_SATP_H_

#include <stdint.h>
#include "csr.h"

/* The three things mmu.c asks of the CPU: read and load the register that names the
 * page-table root, and drop translations it has cached. tests/riscv_mmu_host_stubs.h
 * replaces them for the host test. */
static inline uint64_t arch_read_satp(void) {
    return csr_read(satp);
}

/* Every address space uses address-space ID 0, so a new root makes every cached
 * translation stale: drop them all. */
static inline void arch_write_satp(uint64_t satp) {
    csr_write(satp, satp);
    __asm__ volatile ("sfence.vma" : : : "memory");
}

static inline void arch_flush_page(uint64_t virt_addr) {
    __asm__ volatile ("sfence.vma %0" : : "r"((uintptr_t)virt_addr) : "memory");
}

#endif /* !_ARCH_RISCV_COMMON_SATP_H_ */
