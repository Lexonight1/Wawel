#ifndef _ARCH_NEWCPU_COMMON_MEMORY_MAP_ARCH_H_
#define _ARCH_NEWCPU_COMMON_MEMORY_MAP_ARCH_H_

#include <stdint.h>
#include "user_abi.h"

/* This CPU's half of ports/outbound/memory_map.h: the RAM the frame allocator manages, and
 * where the kernel reaches it. */
#error "blank: where RAM starts, and no more of it than the kernel maps"
#define ARCH_RAM_BASE   0x80000000ULL
#define ARCH_RAM_LIMIT  0xC0000000ULL

/* With RAM at its own addresses a physical address is its own pointer, which only works
 * while user programs live outside the window. */
_Static_assert(ARCH_RAM_LIMIT <= USER_CODE_BASE || ARCH_RAM_BASE >= ARCH_USER_VADDR_MAX,
               "RAM mapped at its own addresses must not overlap user addresses");

#error "blank: where RAM lies among user addresses the kernel maps it elsewhere, and these two add and take off the difference (arm_64)"
static inline void *arch_phys_ptr(uint64_t phys) {
    return (void *)(uintptr_t)phys;
}

static inline uint64_t arch_ptr_phys(const void *ptr) {
    return (uint64_t)(uintptr_t)ptr;
}

#endif /* !_ARCH_NEWCPU_COMMON_MEMORY_MAP_ARCH_H_ */
