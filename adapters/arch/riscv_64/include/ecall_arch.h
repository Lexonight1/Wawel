#ifndef _ARCH_RISCV_64_ECALL_ARCH_H_
#define _ARCH_RISCV_64_ECALL_ARCH_H_

#include <stdint.h>

/* The user-mode half of the convention in syscall_frame_arch.h: ECALL with the number in
 * a7 and arguments in a0 to a3; the result comes back in a0. The kernel restores every
 * other register, except for the calls that return extra results in a1, a2, a3. */

static inline uint64_t exo_syscall4(uint64_t number, uint64_t arg0, uint64_t arg1, uint64_t arg2,
                                    uint64_t arg3) {
    register uint64_t a0 __asm__("a0") = arg0;
    register uint64_t a1 __asm__("a1") = arg1;
    register uint64_t a2 __asm__("a2") = arg2;
    register uint64_t a3 __asm__("a3") = arg3;
    register uint64_t a7 __asm__("a7") = number;
    __asm__ volatile ("ecall" : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3), "r"(a7) : "memory");
    return a0;
}

/* One argument in; the result and the three extra results out. A call that sets fewer
 * extra results leaves the others as the registers were. */
static inline uint64_t exo_syscall1_extra(uint64_t number, uint64_t arg0, uint64_t extra[3]) {
    register uint64_t a0 __asm__("a0") = arg0;
    register uint64_t a1 __asm__("a1") = 0;
    register uint64_t a2 __asm__("a2") = 0;
    register uint64_t a3 __asm__("a3") = 0;
    register uint64_t a7 __asm__("a7") = number;
    __asm__ volatile ("ecall" : "+r"(a0), "+r"(a1), "+r"(a2), "+r"(a3) : "r"(a7) : "memory");
    extra[0] = a1;
    extra[1] = a2;
    extra[2] = a3;
    return a0;
}

#endif /* !_ARCH_RISCV_64_ECALL_ARCH_H_ */
