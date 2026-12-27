#ifndef _TEST_PMM_HIGH_MEMORY_MAP_ARCH_H_
#define _TEST_PMM_HIGH_MEMORY_MAP_ARCH_H_
#include <stdint.h>
/* Shadows the architecture's header in the second build of tests/pmm_test.c: RAM that
 * starts at 2 GiB, as on QEMU's RISC-V "virt" machine, here 64 MiB of it. */
#define ARCH_RAM_BASE   0x80000000ULL
#define ARCH_RAM_LIMIT  0x84000000ULL
static inline void *arch_phys_ptr(uint64_t phys) { return (void *)(uintptr_t)phys; }
static inline uint64_t arch_ptr_phys(const void *ptr) { return (uint64_t)(uintptr_t)ptr; }
#endif
