#ifndef _ARCH_NEWCPU_COMMON_PAGING_H_
#define _ARCH_NEWCPU_COMMON_PAGING_H_

#include <stdint.h>
#include "size_arch.h"

/* A page table is one frame of entries as wide as a register (mmu.c). */
typedef uintptr_t page_entry_t;
#error "blank: is that so here? How many entries has a root table?"
#define PT_ENTRIES (4096U / WORD)

/* Fill a root page table with the kernel's own mappings, closed to user mode: the devices,
 * and all of RAM up to `ram_end`, not only the window the frame allocator manages, since
 * the device tree may lie at the top of it. */
void newcpu_kernel_root_init(page_entry_t *root, uint64_t ram_end);

#endif /* !_ARCH_NEWCPU_COMMON_PAGING_H_ */
