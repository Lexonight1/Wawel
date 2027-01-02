#ifndef _ARCH_NEWCPU_COMMON_USER_SYSCALL_H_
#define _ARCH_NEWCPU_COMMON_USER_SYSCALL_H_

#include <stdint.h>
/* The program's half of the syscall convention, which is each size's own, beside the
 * kernel's half (syscall_frame_arch.h). */
#include "ecall_arch.h"
#include "counter_arch.h"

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

/* The CPU's free-running counter, which the kernel lets user mode read. */
static inline uint64_t exo_arch_cycles(void) {
    return machine_counter();
}

#endif /* !_ARCH_NEWCPU_COMMON_USER_SYSCALL_H_ */
