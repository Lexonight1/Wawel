#ifndef _ARCH_NEWCPU_SIZE_ECALL_ARCH_H_
#define _ARCH_NEWCPU_SIZE_ECALL_ARCH_H_

#include <stdint.h>

/* The program's half of the convention in syscall_frame_arch.h. The kernel restores every
 * register but those that carry results. The instruction's statement says that memory
 * changes ("memory"): a syscall reads and writes its caller's. */

static inline uint64_t exo_syscall4(uint64_t number, uint64_t arg0, uint64_t arg1, uint64_t arg2,
                                    uint64_t arg3) {
#error "blank: the instruction that calls the kernel"
    return 0;
}

/* One argument in; the result and the three further results out. A call that sets fewer
 * leaves the others as the registers were. */
static inline uint64_t exo_syscall1_extra(uint64_t number, uint64_t arg0, uint64_t extra[3]) {
#error "blank"
    return 0;
}

#endif /* !_ARCH_NEWCPU_SIZE_ECALL_ARCH_H_ */
