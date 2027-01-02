#ifndef _ARCH_X86_COMMON_CR3_H_
#define _ARCH_X86_COMMON_CR3_H_

#include <stdint.h>

static inline uint64_t arch_read_cr3(void) { return 0; }
static inline void arch_write_cr3(uint64_t root) { (void)root; }
static inline void arch_invlpg(uint64_t page) { (void)page; }

#endif
