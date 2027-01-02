#ifndef _ARCH_RISCV_64_SYSCALL_FRAME_ARCH_H_
#define _ARCH_RISCV_64_SYSCALL_FRAME_ARCH_H_

#include <stdint.h>

/* The 64-bit RISC-V half of ports/outbound/syscall_frame.h, inline because every syscall goes
 * through it.
 *
 * ECALL convention, the one the RISC-V calling convention suggests: number in a7;
 * arguments in a0 to a3; result in a0; further results in a1, a2, a3. The further
 * results share registers with arguments, which the port allows: the syscall layer
 * reads its arguments first.
 *
 * The frame is addressed by slot, in units of one saved 64-bit register, so that
 * struct trapframe stays an incomplete type for the syscall layer. frame.h, which
 * defines the struct, checks every slot against it. */
struct trapframe;

enum riscv_frame_slot {
    RISCV_FRAME_A0 = 9,
    RISCV_FRAME_A1 = 10,
    RISCV_FRAME_A2 = 11,
    RISCV_FRAME_A3 = 12,
    RISCV_FRAME_A7 = 16,
};
#define RISCV_SYSCALL_SLOTS(IS) \
    IS(RISCV_FRAME_A0, a0) IS(RISCV_FRAME_A1, a1) IS(RISCV_FRAME_A2, a2) IS(RISCV_FRAME_A3, a3) \
    IS(RISCV_FRAME_A7, a7)

static inline uint64_t riscv_frame_read(const struct trapframe *tf, enum riscv_frame_slot slot) {
    return ((const uint64_t *)tf)[slot];
}

static inline void riscv_frame_write(struct trapframe *tf, enum riscv_frame_slot slot, uint64_t value) {
    ((uint64_t *)tf)[slot] = value;
}

static inline uint64_t arch_syscall_number(const struct trapframe *tf) {
    return riscv_frame_read(tf, RISCV_FRAME_A7);
}

static inline uint64_t arch_syscall_arg(const struct trapframe *tf, unsigned index) {
    return index < 4 ? riscv_frame_read(tf, (enum riscv_frame_slot)(RISCV_FRAME_A0 + index)) : 0;
}

static inline void arch_syscall_return(struct trapframe *tf, uint64_t value) {
    riscv_frame_write(tf, RISCV_FRAME_A0, value);
}

static inline uint64_t arch_syscall_result(const struct trapframe *tf) {
    return riscv_frame_read(tf, RISCV_FRAME_A0);
}

static inline void arch_syscall_return_extra(struct trapframe *tf, unsigned index, uint64_t value) {
    if (index >= 1 && index <= 3)
        riscv_frame_write(tf, (enum riscv_frame_slot)(RISCV_FRAME_A0 + index), value);
}

#endif /* !_ARCH_RISCV_64_SYSCALL_FRAME_ARCH_H_ */
