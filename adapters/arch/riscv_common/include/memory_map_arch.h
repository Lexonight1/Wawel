#ifndef _ARCH_RISCV_COMMON_MEMORY_MAP_ARCH_H_
#define _ARCH_RISCV_COMMON_MEMORY_MAP_ARCH_H_

#include <stdint.h>
#include "user_abi.h"

/* The RISC-V half of ports/outbound/memory_map.h.
 *
 * RAM starts at 2 GiB on QEMU's virt machine and on the boards it models. The kernel
 * manages the first gigabyte of it, which one top-level page table entry maps. What is
 * RAM inside the window, and what of it the firmware keeps, comes from the device tree. */
#define ARCH_RAM_BASE   0x80000000ULL
#define ARCH_RAM_LIMIT  0xC0000000ULL

/* The window is used at its own addresses, with paging off and on, so a physical address
 * is its own pointer. That only works while user programs live outside the window. */
_Static_assert(ARCH_RAM_LIMIT <= USER_CODE_BASE || ARCH_RAM_BASE >= ARCH_USER_VADDR_MAX,
               "RAM mapped at its own addresses must not overlap user addresses");

#ifndef EXO_RAM_ALIAS_TEST
static inline void *arch_phys_ptr(uint64_t phys) {
    return (void *)(uintptr_t)phys;
}

static inline uint64_t arch_ptr_phys(const void *ptr) {
    return (uint64_t)(uintptr_t)ptr;
}
#else
/* A test build (-DEXO_RAM_ALIAS_TEST) for the one thing this machine cannot show as it
 * is: that no code takes a physical address for a pointer. Once paging is on, the kernel
 * reaches RAM and the devices at their addresses plus RISCV_RAM_ALIAS, and RAM at its own
 * addresses is unmapped but for the kernel's image, so a cast where arch_phys_ptr() was
 * meant is a fault in the kernel. A pointer into the image is its own physical address;
 * one from arch_phys_ptr() is not: arch_ptr_phys() tells them apart by where they lie. */
#if UINTPTR_MAX == UINT32_MAX
#error "EXO_RAM_ALIAS_TEST is for riscv_64: 32 bits of address have no room for a second view of RAM"
#endif
#define RISCV_RAM_ALIAS 0x2000000000ULL
extern uint64_t riscv_ram_alias; /* 0 until paging is on, RISCV_RAM_ALIAS after */

static inline void *arch_phys_ptr(uint64_t phys) {
    return (void *)(uintptr_t)(phys + riscv_ram_alias);
}

static inline uint64_t arch_ptr_phys(const void *ptr) {
    uint64_t address = (uint64_t)(uintptr_t)ptr;
    return address >= RISCV_RAM_ALIAS ? address - RISCV_RAM_ALIAS : address;
}
#endif

#endif /* !_ARCH_RISCV_COMMON_MEMORY_MAP_ARCH_H_ */
