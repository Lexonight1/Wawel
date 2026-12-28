#ifndef _ARCH_AARCH64_SYSCALL_FRAME_ARCH_H_
#define _ARCH_AARCH64_SYSCALL_FRAME_ARCH_H_

#include <stdint.h>

/* The aarch64 half of ports/outbound/syscall_frame.h, inline because every syscall goes
 * through it.
 *
 * SVC convention, the one Linux uses on this CPU: number in x8; arguments in x0 to x3;
 * result in x0; further results in x1, x2, x3. The further results share registers with
 * arguments, which the port allows: the syscall layer reads its arguments first.
 *
 * The frame is addressed by slot, in units of one saved 64-bit register, so that
 * struct trapframe stays an incomplete type for the syscall layer. frame.h, which
 * defines the struct, checks every slot against it. */
struct trapframe;

enum aarch64_frame_slot {
    AARCH64_FRAME_X0 = 0,
    AARCH64_FRAME_X1 = 1,
    AARCH64_FRAME_X2 = 2,
    AARCH64_FRAME_X3 = 3,
    AARCH64_FRAME_X8 = 8,
};

static inline uint64_t aarch64_frame_read(const struct trapframe *tf, enum aarch64_frame_slot slot) {
    return ((const uint64_t *)tf)[slot];
}

static inline void aarch64_frame_write(struct trapframe *tf, enum aarch64_frame_slot slot, uint64_t value) {
    ((uint64_t *)tf)[slot] = value;
}

static inline uint64_t arch_syscall_number(const struct trapframe *tf) {
    return aarch64_frame_read(tf, AARCH64_FRAME_X8);
}

static inline uint64_t arch_syscall_arg(const struct trapframe *tf, unsigned index) {
    return index < 4 ? aarch64_frame_read(tf, (enum aarch64_frame_slot)(AARCH64_FRAME_X0 + index)) : 0;
}

static inline void arch_syscall_return(struct trapframe *tf, uint64_t value) {
    aarch64_frame_write(tf, AARCH64_FRAME_X0, value);
}

static inline uint64_t arch_syscall_result(const struct trapframe *tf) {
    return aarch64_frame_read(tf, AARCH64_FRAME_X0);
}

static inline void arch_syscall_return_extra(struct trapframe *tf, unsigned index, uint64_t value) {
    if (index >= 1 && index <= 3)
        aarch64_frame_write(tf, (enum aarch64_frame_slot)(AARCH64_FRAME_X0 + index), value);
}

#endif /* !_ARCH_AARCH64_SYSCALL_FRAME_ARCH_H_ */
