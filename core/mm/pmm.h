#ifndef _MM_PMM_H_
#define _MM_PMM_H_

#include <stdint.h>
#include <stddef.h>
#include "memory_map.h"

#define PAGE_SIZE       4096ULL
#define PAGE_SHIFT      12
/* One past the highest physical address a frame can have: the end of the RAM window. */
#define PMM_MAX_PHYS    ARCH_RAM_LIMIT

/* Build the frame bitmap from the architecture's memory map (arch_memory_next()): every
 * frame of the RAM window is in use except what the map calls usable. `info` is passed
 * through to the architecture. */
void pmm_init(const struct boot_info *info);

/* Allocate/free a single 4 KiB physical frame (returns 0 on OOM). Freeing an address
 * outside the RAM window, or one that is not a frame's, does nothing. */
uint64_t pmm_alloc_frame(void);
void     pmm_free_frame(uint64_t phys_addr);

/* Allocate 'count' physically contiguous 4 KiB frames (useful for DMA) */
uint64_t pmm_alloc_contiguous(size_t count);

/* Frames free now (SYS_MEM_INFO) */
uint64_t pmm_free_frames(void);

#endif /* !_MM_PMM_H_ */
