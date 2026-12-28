#ifndef _ARCH_AARCH64_USER_SYSCALL_H_
#define _ARCH_AARCH64_USER_SYSCALL_H_

#include <stdint.h>

/* The user-mode half of the convention in syscall_frame_arch.h: SVC with the number in
 * x8 and arguments in x0 to x3; the result comes back in x0. The kernel restores every
 * other register, except for the calls that return extra results in x1, x2, x3. */

static inline uint64_t exo_syscall4(uint64_t number, uint64_t arg0, uint64_t arg1, uint64_t arg2,
                                    uint64_t arg3) {
    register uint64_t x0 __asm__("x0") = arg0;
    register uint64_t x1 __asm__("x1") = arg1;
    register uint64_t x2 __asm__("x2") = arg2;
    register uint64_t x3 __asm__("x3") = arg3;
    register uint64_t x8 __asm__("x8") = number;
    __asm__ volatile ("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3), "r"(x8) : "memory");
    return x0;
}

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

/* One argument in; the result and the three extra results out. A call that sets fewer
 * extra results leaves the others as the registers were. */
static inline uint64_t exo_syscall1_extra(uint64_t number, uint64_t arg0, uint64_t extra[3]) {
    register uint64_t x0 __asm__("x0") = arg0;
    register uint64_t x1 __asm__("x1") = 0;
    register uint64_t x2 __asm__("x2") = 0;
    register uint64_t x3 __asm__("x3") = 0;
    register uint64_t x8 __asm__("x8") = number;
    __asm__ volatile ("svc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) : "r"(x8) : "memory");
    extra[0] = x1;
    extra[1] = x2;
    extra[2] = x3;
    return x0;
}

/* The CPU's free-running counter (the virtual counter, which the kernel lets user mode
 * read): ticks at the rate the CPU states, not instructions or clock cycles. */
static inline uint64_t exo_arch_cycles(void) {
    uint64_t now;
    __asm__ volatile ("mrs %0, CNTVCT_EL0" : "=r"(now));
    return now;
}

#endif /* !_ARCH_AARCH64_USER_SYSCALL_H_ */
