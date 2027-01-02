#ifndef _ARCH_X86_32_USER_SYSCALL_H_
#define _ARCH_X86_32_USER_SYSCALL_H_

#include <stdbool.h>
#include <stdint.h>

/* The Ring-3 half of the convention in syscall_frame_arch.h: INT 0x80 with the number in
 * EAX and the address of four 64-bit arguments in ECX, 0 for none; the result comes back
 * in EDX:EAX, and the further results of the calls that have any in the same four
 * values. The kernel restores every other register. */
static inline uint64_t x86_int80(uint64_t number, uint64_t *block) {
    uint64_t result;
    __asm__ volatile ("int $0x80" : "=A"(result) : "a"((uint32_t)number), "c"(block) : "memory");
    return result;
}

static inline uint64_t exo_syscall0(uint64_t number) {
    return x86_int80(number, 0);
}

static inline uint64_t exo_syscall4(uint64_t number, uint64_t a0, uint64_t a1, uint64_t a2,
                                    uint64_t a3) {
    uint64_t block[4] = {a0, a1, a2, a3};
    return x86_int80(number, block);
}

static inline uint64_t exo_syscall1(uint64_t number, uint64_t a0) {
    return exo_syscall4(number, a0, 0, 0, 0);
}

static inline uint64_t exo_syscall2(uint64_t number, uint64_t a0, uint64_t a1) {
    return exo_syscall4(number, a0, a1, 0, 0);
}

static inline uint64_t exo_syscall3(uint64_t number, uint64_t a0, uint64_t a1, uint64_t a2) {
    return exo_syscall4(number, a0, a1, a2, 0);
}

/* One argument in; the result and the three extra results out. A call that sets fewer
 * extra results leaves the others 0. */
static inline uint64_t exo_syscall1_extra(uint64_t number, uint64_t a0, uint64_t extra[3]) {
    uint64_t block[4] = {a0, 0, 0, 0};
    uint64_t result = x86_int80(number, block);
    for (int i = 0; i < 3; i++) extra[i] = block[i + 1];
    return result;
}

/* The CPU's cycle counter (the TSC), read after every earlier instruction has finished. */
static inline uint64_t exo_arch_cycles(void) {
    uint32_t lo, hi;
    __asm__ volatile ("lfence; rdtsc" : "=a"(lo), "=d"(hi) : : "memory");
    return ((uint64_t)hi << 32) | lo;
}

#endif /* !_ARCH_X86_32_USER_SYSCALL_H_ */
