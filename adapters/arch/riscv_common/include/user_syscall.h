#ifndef _ARCH_RISCV_COMMON_USER_SYSCALL_H_
#define _ARCH_RISCV_COMMON_USER_SYSCALL_H_

#include <stdint.h>

/* The user-mode half of the syscall convention, which is each size's own: ecall_arch.h has
 * exo_syscall4() and exo_syscall1_extra() beside the kernel's half (syscall_frame_arch.h). */
#include "ecall_arch.h"
#include "time_csr.h"

static inline uint64_t exo_syscall0(uint64_t number) {
    return exo_syscall4(number, 0, 0, 0, 0);
}

static inline uint64_t exo_syscall1(uint64_t number, uint64_t arg0) {
    return exo_syscall4(number, arg0, 0, 0, 0);
}

static inline uint64_t exo_syscall2(uint64_t number, uint64_t arg0, uint64_t arg1) {
    return exo_syscall4(number, arg0, arg1, 0, 0);
}

static inline uint64_t exo_syscall3(uint64_t number, uint64_t arg0, uint64_t arg1, uint64_t arg2) {
    return exo_syscall4(number, arg0, arg1, arg2, 0);
}

/* The CPU's free-running counter (the time CSR, which the kernel lets user mode read):
 * ticks of the machine's timebase, not instructions or clock cycles. */
static inline uint64_t exo_arch_cycles(void) {
    return riscv_time();
}

#endif /* !_ARCH_RISCV_COMMON_USER_SYSCALL_H_ */
