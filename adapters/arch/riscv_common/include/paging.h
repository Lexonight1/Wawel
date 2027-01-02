#ifndef _ARCH_RISCV_COMMON_PAGING_H_
#define _ARCH_RISCV_COMMON_PAGING_H_

#include <stdint.h>

#include "size_arch.h"

/* A page table is one frame of entries as wide as a register (mmu.c). */
typedef uintptr_t page_entry_t;
#define PT_ENTRIES (1U << PT_INDEX_BITS)

/* Fill a root page table with the kernel's own mappings, each
 * at its own addresses and closed to user mode: the machine's devices in the gigabyte
 * from address 0, and RAM from ARCH_RAM_BASE to `ram_end`, rounded up to the page that one
 * root entry maps (a gigabyte with Sv39, 4 MiB with Sv32). That is
 * all of RAM and not only the window the frame allocator manages: the firmware puts the
 * device tree at the top of RAM, wherever that is. */
void riscv_kernel_root_init(page_entry_t *root, uint64_t ram_end);

#endif /* !_ARCH_RISCV_COMMON_PAGING_H_ */
