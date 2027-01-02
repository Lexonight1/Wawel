#ifndef _ARCH_X86_64_USER_SYSCALL_H_
#define _ARCH_X86_64_USER_SYSCALL_H_

#include <stdbool.h>
#include <stdint.h>

/* The Ring-3 half of the convention in syscall_frame_arch.h: INT 0x80 with the number in RAX
 * and arguments in RDI, RSI, RDX, R10; the result comes back in RAX. The kernel restores
 * every other register, except for the calls that return extra results in RDX, R8, R9. */

static inline uint64_t exo_syscall0(uint64_t number) {
    uint64_t ret;
    __asm__ volatile ("int $0x80" : "=a"(ret) : "0"(number) : "rcx", "r11", "memory");
    return ret;
}

static inline uint64_t exo_syscall1(uint64_t number, uint64_t a0) {
    uint64_t ret;
    __asm__ volatile ("int $0x80" : "=a"(ret) : "0"(number), "D"(a0) : "rcx", "r11", "memory");
    return ret;
}

static inline uint64_t exo_syscall2(uint64_t number, uint64_t a0, uint64_t a1) {
    uint64_t ret;
    __asm__ volatile ("int $0x80" : "=a"(ret) : "0"(number), "D"(a0), "S"(a1)
                      : "rcx", "r11", "memory");
    return ret;
}

static inline uint64_t exo_syscall3(uint64_t number, uint64_t a0, uint64_t a1, uint64_t a2) {
    uint64_t ret;
    __asm__ volatile ("int $0x80" : "=a"(ret) : "0"(number), "D"(a0), "S"(a1), "d"(a2)
                      : "rcx", "r11", "memory");
    return ret;
}

static inline uint64_t exo_syscall4(uint64_t number, uint64_t a0, uint64_t a1, uint64_t a2,
                                    uint64_t a3) {
    uint64_t ret;
    register uint64_t r10 __asm__("r10") = a3;
    __asm__ volatile ("int $0x80" : "=a"(ret) : "0"(number), "D"(a0), "S"(a1), "d"(a2), "r"(r10)
                      : "rcx", "r11", "memory");
    return ret;
}

/* One argument in; the result and the three extra results out. A call that sets fewer
 * extra results leaves the others as the registers were. */
static inline uint64_t exo_syscall1_extra(uint64_t number, uint64_t a0, uint64_t extra[3]) {
    uint64_t ret, first;
    register uint64_t second __asm__("r8");
    register uint64_t third __asm__("r9");
    __asm__ volatile ("int $0x80" : "=a"(ret), "=d"(first), "=r"(second), "=r"(third)
                      : "0"(number), "D"(a0) : "rcx", "r11", "memory");
    extra[0] = first;
    extra[1] = second;
    extra[2] = third;
    return ret;
}

/* The CPU's cycle counter (the TSC), read after every earlier instruction has finished. */
static inline uint64_t exo_arch_cycles(void) {
    uint32_t lo, hi;
    __asm__ volatile ("lfence; rdtsc" : "=a"(lo), "=d"(hi) : : "memory");
    return ((uint64_t)hi << 32) | lo;
}

#endif /* !_ARCH_X86_64_USER_SYSCALL_H_ */
