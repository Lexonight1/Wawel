#ifndef _ARCH_ARM64_SYSCALL_FRAME_ARCH_H_
#define _ARCH_ARM64_SYSCALL_FRAME_ARCH_H_

#include <stdint.h>

/* The 64-bit ARM half of ports/outbound/syscall_frame.h, inline because every syscall goes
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

enum arm64_frame_slot {
    ARM64_FRAME_X0 = 0,
    ARM64_FRAME_X1 = 1,
    ARM64_FRAME_X2 = 2,
    ARM64_FRAME_X3 = 3,
    ARM64_FRAME_X8 = 8,
};

static inline uint64_t arm64_frame_read(const struct trapframe *tf, enum arm64_frame_slot slot) {
    return ((const uint64_t *)tf)[slot];
}

static inline void arm64_frame_write(struct trapframe *tf, enum arm64_frame_slot slot, uint64_t value) {
    ((uint64_t *)tf)[slot] = value;
}

static inline uint64_t arch_syscall_number(const struct trapframe *tf) {
    return arm64_frame_read(tf, ARM64_FRAME_X8);
}

static inline uint64_t arch_syscall_arg(const struct trapframe *tf, unsigned index) {
    return index < 4 ? arm64_frame_read(tf, (enum arm64_frame_slot)(ARM64_FRAME_X0 + index)) : 0;
}

static inline void arch_syscall_return(struct trapframe *tf, uint64_t value) {
    arm64_frame_write(tf, ARM64_FRAME_X0, value);
}

static inline uint64_t arch_syscall_result(const struct trapframe *tf) {
    return arm64_frame_read(tf, ARM64_FRAME_X0);
}

static inline void arch_syscall_return_extra(struct trapframe *tf, unsigned index, uint64_t value) {
    if (index >= 1 && index <= 3)
        arm64_frame_write(tf, (enum arm64_frame_slot)(ARM64_FRAME_X0 + index), value);
}

#endif /* !_ARCH_ARM64_SYSCALL_FRAME_ARCH_H_ */
