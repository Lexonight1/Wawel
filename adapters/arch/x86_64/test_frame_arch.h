#ifndef _ARCH_X86_64_TEST_FRAME_ARCH_H_
#define _ARCH_X86_64_TEST_FRAME_ARCH_H_

#include "idt.h"

/* For host tests of the syscall layer: the caller's side of the syscall convention, so a
 * test can build a frame and read its results without naming a register. It also makes
 * struct trapframe a complete type, which a test needs to hold one. Every architecture
 * supplies this file with these three functions; syscall_frame_arch.h is the kernel's
 * side of the same convention. */

/* The frame of a task that has just made syscall `number` with these arguments. */
static inline struct trapframe test_syscall_frame(uint64_t number, uint64_t arg0, uint64_t arg1,
                                                  uint64_t arg2, uint64_t arg3) {
    return (struct trapframe){.rax = number, .rdi = arg0, .rsi = arg1, .rdx = arg2, .r10 = arg3};
}

/* What the task sees the syscall return. */
static inline uint64_t test_syscall_result(const struct trapframe *tf) {
    return tf->rax;
}

/* Extra result `index`, 1 to 3, as arch_syscall_return_extra() numbers them. */
static inline uint64_t test_syscall_result_extra(const struct trapframe *tf, unsigned index) {
    switch (index) {
    case 1: return tf->rdx;
    case 2: return tf->r8;
    case 3: return tf->r9;
    default: return 0;
    }
}

#endif /* !_ARCH_X86_64_TEST_FRAME_ARCH_H_ */
