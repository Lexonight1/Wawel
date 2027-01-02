/* Stands in for adapters/arch/riscv_common/include/satp.h in the host test of the Sv39 page tables:
 * a variable for the register, and counters for the flushes. */
#ifndef _ARCH_RISCV_COMMON_SATP_H_
#define _ARCH_RISCV_COMMON_SATP_H_

#include <stdint.h>

static uint64_t fake_satp;
static unsigned flushed_pages, flushed_everything;

static inline uint64_t arch_read_satp(void) { return fake_satp; }
static inline void arch_write_satp(uint64_t satp) { fake_satp = satp; flushed_everything++; }
static inline void arch_flush_page(uint64_t virt_addr) { (void)virt_addr; flushed_pages++; }

#endif
