#ifndef _ARCH_X86_COMMON_USER_ACCESS_ARCH_H_
#define _ARCH_X86_COMMON_USER_ACCESS_ARCH_H_

#include <stdint.h>

/* The x86 half of ports/outbound/user_access.h, inline because it brackets every copy
 * between the kernel and a user program.
 *
 * SMAP: with CR4.SMAP set, Ring 0 may touch a user page only while RFLAGS.AC is set.
 * STAC sets it and CLAC clears it. Both are undefined instructions on a CPU without SMAP,
 * hence the check; cpu.c sets the CR4 bit at boot when CPUID reports the feature.
 *
 * always_inline: at -Os the compiler otherwise keeps one out-of-line copy per file that
 * has several windows and calls it (syscall_io.c did, 17 calls). */
#define X86_ALWAYS_INLINE static inline __attribute__((always_inline))

#define CR4_SMAP (1ULL << 21)

X86_ALWAYS_INLINE uint64_t x86_read_cr4(void) {
    uintptr_t cr4;
    __asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));
    return cr4;
}

X86_ALWAYS_INLINE void arch_user_access_begin(void) {
    if (x86_read_cr4() & CR4_SMAP) __asm__ volatile ("stac" ::: "cc", "memory");
}

X86_ALWAYS_INLINE void arch_user_access_end(void) {
    if (x86_read_cr4() & CR4_SMAP) __asm__ volatile ("clac" ::: "cc", "memory");
}

#endif /* !_ARCH_X86_COMMON_USER_ACCESS_ARCH_H_ */
