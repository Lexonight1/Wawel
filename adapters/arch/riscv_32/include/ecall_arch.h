#ifndef _ARCH_RISCV_32_ECALL_ARCH_H_
#define _ARCH_RISCV_32_ECALL_ARCH_H_

#include <stdint.h>

/* The user-mode half of the convention in syscall_frame_arch.h: ECALL with the number in
 * t0 and four arguments of 64 bits in a0 to a7, the low half of each first; the result
 * comes back in a0 and a1, and the further results of the calls that have any in a2 to
 * a7. The kernel restores every other register.
 *
 * Each register is named by itself: which pairs a compiler gives a 64-bit variable is
 * its own to choose. */

/* The ECALL itself. `pairs` has the four arguments and, afterwards, what the same
 * registers hold then. */
static inline void riscv_ecall(uint64_t number, uint64_t pairs[4]) {
    register uint32_t t0 __asm__("t0") = (uint32_t)number;
    register uint32_t a0 __asm__("a0") = (uint32_t)pairs[0];
    register uint32_t a1 __asm__("a1") = (uint32_t)(pairs[0] >> 32);
    register uint32_t a2 __asm__("a2") = (uint32_t)pairs[1];
    register uint32_t a3 __asm__("a3") = (uint32_t)(pairs[1] >> 32);
    register uint32_t a4 __asm__("a4") = (uint32_t)pairs[2];
    register uint32_t a5 __asm__("a5") = (uint32_t)(pairs[2] >> 32);
    register uint32_t a6 __asm__("a6") = (uint32_t)pairs[3];
    register uint32_t a7 __asm__("a7") = (uint32_t)(pairs[3] >> 32);
    __asm__ volatile ("ecall" : "+r"(a0), "+r"(a1), "+r"(a2), "+r"(a3), "+r"(a4), "+r"(a5), "+r"(a6),
                      "+r"(a7) : "r"(t0) : "memory");
    pairs[0] = (uint64_t)a1 << 32 | a0;
    pairs[1] = (uint64_t)a3 << 32 | a2;
    pairs[2] = (uint64_t)a5 << 32 | a4;
    pairs[3] = (uint64_t)a7 << 32 | a6;
}

static inline uint64_t exo_syscall4(uint64_t number, uint64_t arg0, uint64_t arg1, uint64_t arg2,
                                    uint64_t arg3) {
    uint64_t pairs[4] = {arg0, arg1, arg2, arg3};
    riscv_ecall(number, pairs);
    return pairs[0];
}

/* One argument in; the result and the three extra results out. A call that sets fewer
 * extra results leaves the others as the registers were. */
static inline uint64_t exo_syscall1_extra(uint64_t number, uint64_t arg0, uint64_t extra[3]) {
    uint64_t pairs[4] = {arg0, 0, 0, 0};
    riscv_ecall(number, pairs);
    for (int i = 0; i < 3; i++) extra[i] = pairs[i + 1];
    return pairs[0];
}

#endif /* !_ARCH_RISCV_32_ECALL_ARCH_H_ */
