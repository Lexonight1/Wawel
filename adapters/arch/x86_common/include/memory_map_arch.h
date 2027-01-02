#ifndef _ARCH_X86_COMMON_MEMORY_MAP_ARCH_H_
#define _ARCH_X86_COMMON_MEMORY_MAP_ARCH_H_

#include <stdint.h>
#include "user_abi.h"

/* The x86 half of ports/outbound/memory_map.h.
 *
 * The first megabyte is the PC's: the BIOS data, the boot loader, its page tables and
 * boot_info, the AP trampoline, the VGA and ROM hole. Stage 2 maps the first gigabyte at
 * its own addresses, and that is as far as the kernel can reach by pointer. */
#define ARCH_RAM_BASE   0x00100000ULL
#define ARCH_RAM_LIMIT  0x40000000ULL

/* The window is mapped at its own addresses, so a physical address is its own pointer.
 * That only works while user programs live outside the window. */
_Static_assert(ARCH_RAM_LIMIT <= USER_CODE_BASE || ARCH_RAM_BASE >= ARCH_USER_VADDR_MAX,
               "RAM mapped at its own addresses must not overlap user addresses");

static inline void *arch_phys_ptr(uint64_t phys) {
    return (void *)(uintptr_t)phys;
}

static inline uint64_t arch_ptr_phys(const void *ptr) {
    return (uint64_t)(uintptr_t)ptr;
}

#endif /* !_ARCH_X86_COMMON_MEMORY_MAP_ARCH_H_ */
