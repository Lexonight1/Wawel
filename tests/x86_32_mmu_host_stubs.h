/* Stands in for adapters/arch/x86_common/include/cr3.h in the host test of the 32-bit PC's
 * page tables. Loading CR3 does what the CPU does then: it reads the root's four entries,
 * and uses what it read until CR3 is loaded again. */
#ifndef _ARCH_X86_COMMON_CR3_H_
#define _ARCH_X86_COMMON_CR3_H_

#include <stdint.h>
#include <string.h>

static uint64_t fake_cr3, loaded_root[4];
static unsigned flushed_pages;

static inline uint64_t arch_read_cr3(void) { return fake_cr3; }
static inline void arch_write_cr3(uint64_t root_phys) {
    fake_cr3 = root_phys;
    memcpy(loaded_root, (const void *)(uintptr_t)root_phys, sizeof(loaded_root));
}
static inline void arch_invlpg(uint64_t virt_addr) { (void)virt_addr; flushed_pages++; }

#endif
