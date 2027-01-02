#ifndef _ARCH_RISCV_COMMON_USER_ACCESS_ARCH_H_
#define _ARCH_RISCV_COMMON_USER_ACCESS_ARCH_H_

#include "csr.h"

/* The RISC-V half of ports/outbound/user_access.h, inline because it brackets every
 * copy between the kernel and a user program.
 *
 * Supervisor mode may read and write a user page only while sstatus.SUM is set; with it
 * clear such an access is a page fault. Every RISC-V CPU with supervisor mode has the
 * bit, so there is nothing to detect. always_inline for the reason the PC's file gives.
 *
 * The "memory" in each statement is what keeps the window around the access: without
 * it the compiler takes the two for statements that touch no memory and is free to move
 * a load past them. It did: the first read of a task's string happened one instruction
 * after the window had closed, and faulted. */
static inline __attribute__((always_inline)) void arch_user_access_begin(void) {
    __asm__ volatile ("csrs sstatus, %0" : : "r"(SSTATUS_SUM) : "memory");
}

static inline __attribute__((always_inline)) void arch_user_access_end(void) {
    __asm__ volatile ("csrc sstatus, %0" : : "r"(SSTATUS_SUM) : "memory");
}

#endif /* !_ARCH_RISCV_COMMON_USER_ACCESS_ARCH_H_ */
