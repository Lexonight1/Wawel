#ifndef _ARCH_X86_COMMON_FPU_SWITCH_H_
#define _ARCH_X86_COMMON_FPU_SWITCH_H_

#include <stdint.h>

/* CR0.TS: while it is set, every x87, MMX and SSE instruction is a #NM exception. */
#define CR0_TS (1ULL << 3)

static inline void x86_fpu_on(void) {
    __asm__ volatile ("clts" ::: "memory");
}

static inline void x86_fpu_off(void) {
    uintptr_t cr0;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile ("mov %0, %%cr0" : : "r"(cr0 | (uintptr_t)CR0_TS) : "memory");
}

#endif /* !_ARCH_X86_COMMON_FPU_SWITCH_H_ */
