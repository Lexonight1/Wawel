#ifndef _ARCH_X86_32_TEST_FRAME_ARCH_H_
#define _ARCH_X86_32_TEST_FRAME_ARCH_H_

#include "idt.h"

/* For host tests of the syscall layer: the caller's side of the syscall convention, so a
 * test can build a frame and read its results without naming a register. It also makes
 * struct trapframe a complete type, which a test needs to hold one. Every architecture
 * supplies this file with these three functions; syscall_frame_arch.h is the kernel's
 * side of the same convention. */

/* The frame of a task that has just made syscall `number` with these arguments, which
 * have been fetched from its memory. */
static inline struct trapframe test_syscall_frame(uint64_t number, uint64_t arg0, uint64_t arg1,
                                                  uint64_t arg2, uint64_t arg3) {
    return (struct trapframe){
        .eax = (uint32_t)number,
        .values = {(uint32_t)arg0, (uint32_t)(arg0 >> 32), (uint32_t)arg1, (uint32_t)(arg1 >> 32),
                   (uint32_t)arg2, (uint32_t)(arg2 >> 32), (uint32_t)arg3, (uint32_t)(arg3 >> 32)},
    };
}

/* What the task sees the syscall return. */
static inline uint64_t test_syscall_result(const struct trapframe *tf) {
    return (uint64_t)tf->edx << 32 | tf->eax;
}

/* Extra result `index`, 1 to 3, as arch_syscall_return_extra() numbers them. */
static inline uint64_t test_syscall_result_extra(const struct trapframe *tf, unsigned index) {
    if (index < 1 || index > 3) return 0;
    return (uint64_t)tf->values[2 * index + 1] << 32 | tf->values[2 * index];
}

#endif /* !_ARCH_X86_32_TEST_FRAME_ARCH_H_ */
