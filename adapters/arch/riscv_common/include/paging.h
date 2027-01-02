#ifndef _ARCH_RISCV_COMMON_PAGING_H_
#define _ARCH_RISCV_COMMON_PAGING_H_

#include <stdint.h>

/* Fill a root page table (512 entries, one frame) with the kernel's own mappings, each
 * at its own addresses and closed to user mode: the machine's devices in the gigabyte
 * from address 0, and RAM from ARCH_RAM_BASE to `ram_end` in whole gigabytes. That is
 * all of RAM and not only the window the frame allocator manages: the firmware puts the
 * device tree at the top of RAM, wherever that is. */
void riscv_kernel_root_init(uint64_t *root, uint64_t ram_end);

#endif /* !_ARCH_RISCV_COMMON_PAGING_H_ */
