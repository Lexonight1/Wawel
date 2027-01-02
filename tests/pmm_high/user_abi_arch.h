#ifndef _TEST_PMM_HIGH_USER_ABI_ARCH_H_
#define _TEST_PMM_HIGH_USER_ABI_ARCH_H_
/* Goes with memory_map_arch.h beside it: user addresses end where that RAM begins. */
#define ARCH_USER_VADDR_MAX 0x80000000ULL
#define ARCH_ELF_MACHINE    243
/* ELFCLASS64 */
#define ARCH_ELF_CLASS      2
#endif
