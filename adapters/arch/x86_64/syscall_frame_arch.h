#ifndef _ARCH_X86_64_SYSCALL_FRAME_ARCH_H_
#define _ARCH_X86_64_SYSCALL_FRAME_ARCH_H_

#include <stdint.h>

/* The x86_64 half of ports/outbound/syscall_frame.h, inline because every syscall goes
 * through it: as function calls these cost 2% of a bare syscall (measured 2026-12-22).
 *
 * INT 0x80 convention: number in RAX; arguments in RDI, RSI, RDX, R10; result in RAX;
 * further results in RDX, R8, R9. user_syscall.h is the Ring-3 half.
 *
 * The frame is addressed by slot, in units of one saved 64-bit register, so that
 * struct trapframe stays an incomplete type for the syscall layer. idt.h, which defines
 * the struct, checks every slot against it. */
struct trapframe;

enum x86_frame_slot {
    X86_FRAME_R10 = 5,
    X86_FRAME_R9 = 6,
    X86_FRAME_R8 = 7,
    X86_FRAME_RDI = 9,
    X86_FRAME_RSI = 10,
    X86_FRAME_RDX = 11,
    X86_FRAME_RAX = 14,
};

static inline uint64_t x86_frame_read(const struct trapframe *tf, enum x86_frame_slot slot) {
    return ((const uint64_t *)tf)[slot];
}

static inline void x86_frame_write(struct trapframe *tf, enum x86_frame_slot slot, uint64_t value) {
    ((uint64_t *)tf)[slot] = value;
}

static inline uint64_t arch_syscall_number(const struct trapframe *tf) {
    return x86_frame_read(tf, X86_FRAME_RAX);
}

static inline uint64_t arch_syscall_arg(const struct trapframe *tf, unsigned index) {
    switch (index) {
    case 0: return x86_frame_read(tf, X86_FRAME_RDI);
    case 1: return x86_frame_read(tf, X86_FRAME_RSI);
    case 2: return x86_frame_read(tf, X86_FRAME_RDX);
    case 3: return x86_frame_read(tf, X86_FRAME_R10);
    default: return 0;
    }
}

static inline void arch_syscall_return(struct trapframe *tf, uint64_t value) {
    x86_frame_write(tf, X86_FRAME_RAX, value);
}

static inline uint64_t arch_syscall_result(const struct trapframe *tf) {
    return x86_frame_read(tf, X86_FRAME_RAX);
}

static inline void arch_syscall_return_extra(struct trapframe *tf, unsigned index, uint64_t value) {
    switch (index) {
    case 1: x86_frame_write(tf, X86_FRAME_RDX, value); break;
    case 2: x86_frame_write(tf, X86_FRAME_R8, value); break;
    case 3: x86_frame_write(tf, X86_FRAME_R9, value); break;
    default: break;
    }
}

#endif /* !_ARCH_X86_64_SYSCALL_FRAME_ARCH_H_ */
