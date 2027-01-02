#ifndef _ARCH_RISCV_32_SYSCALL_FRAME_ARCH_H_
#define _ARCH_RISCV_32_SYSCALL_FRAME_ARCH_H_

#include <stdint.h>

/* The 32-bit RISC-V half of ports/outbound/syscall_frame.h, inline because every syscall
 * goes through it.
 *
 * ECALL convention. Arguments and results are 64 bits wide on every machine, so each has
 * two registers here, the low half in the first: argument n in a(2n) and a(2n + 1), the
 * result in a0 and a1, further result n in a(2n) and a(2n + 1). The four arguments take
 * all eight argument registers, so the number is in t0. The further results share
 * registers with arguments, which the port allows: the syscall layer reads its arguments
 * first.
 *
 * The frame is addressed by slot, in units of one saved register, so that struct
 * trapframe stays an incomplete type for the syscall layer. frame.h, which defines the
 * struct, checks the slots against it. */
struct trapframe;

enum riscv_frame_slot {
    RISCV_FRAME_T0 = 4,
    RISCV_FRAME_A0 = 9, /* and a1 to a7 behind it */
};
#define RISCV_SYSCALL_SLOTS(IS) \
    IS(RISCV_FRAME_T0, t0) IS(RISCV_FRAME_A0, a0) IS(RISCV_FRAME_A0 + 7, a7)

/* Pair `index` of the argument registers: 0 is a0 and a1. */
static inline uint64_t riscv_pair_read(const struct trapframe *tf, unsigned index) {
    const uintptr_t *pair = (const uintptr_t *)tf + RISCV_FRAME_A0 + 2 * index;
    return (uint64_t)pair[1] << 32 | pair[0];
}

static inline void riscv_pair_write(struct trapframe *tf, unsigned index, uint64_t value) {
    uintptr_t *pair = (uintptr_t *)tf + RISCV_FRAME_A0 + 2 * index;
    pair[0] = (uintptr_t)value;
    pair[1] = (uintptr_t)(value >> 32);
}

static inline uint64_t arch_syscall_number(const struct trapframe *tf) {
    return ((const uintptr_t *)tf)[RISCV_FRAME_T0];
}

static inline uint64_t arch_syscall_arg(const struct trapframe *tf, unsigned index) {
    return index < 4 ? riscv_pair_read(tf, index) : 0;
}

static inline void arch_syscall_return(struct trapframe *tf, uint64_t value) {
    riscv_pair_write(tf, 0, value);
}

static inline uint64_t arch_syscall_result(const struct trapframe *tf) {
    return riscv_pair_read(tf, 0);
}

static inline void arch_syscall_return_extra(struct trapframe *tf, unsigned index, uint64_t value) {
    if (index >= 1 && index <= 3) riscv_pair_write(tf, index, value);
}

#endif /* !_ARCH_RISCV_32_SYSCALL_FRAME_ARCH_H_ */
