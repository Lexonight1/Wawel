#ifndef _PORTS_OUTBOUND_MEMORY_MAP_H_
#define _PORTS_OUTBOUND_MEMORY_MAP_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "user_abi.h"

struct boot_info;

/* Physical memory as this machine has it. The architecture defines, in
 * memory_map_arch.h (under adapters/arch), found on the include path, the window of
 * physical addresses the frame allocator manages:
 *
 *   ARCH_RAM_BASE   the lowest, page-aligned and above 0 (0 is "no frame")
 *   ARCH_RAM_LIMIT  one past the highest, page-aligned
 *
 * Memory outside the window is never allocated and never freed.
 *
 * The architecture maps the whole window for the kernel, in every address space, and
 * says where: */

/* The kernel's pointer to physical address `phys` in the RAM window. */
static inline void *arch_phys_ptr(uint64_t phys);
/* The physical address behind a pointer arch_phys_ptr() gave, or behind an address in
 * the kernel's own image. */
static inline uint64_t arch_ptr_phys(const void *ptr);

/* Shared code never casts between the two. An architecture that maps the window at its
 * own addresses defines both as the identity and must keep the window clear of user
 * addresses; one whose RAM sits where user programs live maps it elsewhere and adds the
 * difference. Both are defined inline in memory_map_arch.h. */
#include "memory_map_arch.h"

_Static_assert(ARCH_RAM_BASE > 0 && ARCH_RAM_BASE % ARCH_PAGE_SIZE == 0 &&
               ARCH_RAM_LIMIT > ARCH_RAM_BASE && ARCH_RAM_LIMIT % ARCH_PAGE_SIZE == 0,
               "the RAM window is page-aligned and starts above address 0");

/* One stretch of the machine's memory map: RAM the kernel may allocate from, or memory
 * it must leave alone (firmware, the kernel image, devices). */
struct memory_region {
    uint64_t base;
    uint64_t len;
    bool     usable;
};

/* The memory map, one region at a time, in the order the regions apply: where two
 * overlap, the later one decides. Whatever no region covers is left alone. Start with
 * *cursor = 0; false when none is left. The architecture reads the map from wherever its
 * boot path left it (`info` on a PC) and includes its own kernel image as not usable. */
bool arch_memory_next(const struct boot_info *info, size_t *cursor, struct memory_region *out);

#endif /* !_PORTS_OUTBOUND_MEMORY_MAP_H_ */
