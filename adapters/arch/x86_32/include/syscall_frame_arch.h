#ifndef _ARCH_X86_32_SYSCALL_FRAME_ARCH_H_
#define _ARCH_X86_32_SYSCALL_FRAME_ARCH_H_

#include <stdint.h>

/* The 32-bit x86 half of ports/outbound/syscall_frame.h, inline because every syscall goes
 * through it.
 *
 * INT 0x80 convention. Arguments and results are 64 bits wide on every machine, and four
 * arguments of two registers each are more than this CPU has. So they lie in the caller's
 * memory: ECX says where, a block of four 64-bit values the caller may write, or 0 for a
 * call without arguments. The number is in EAX and the result comes back in EDX:EAX, its
 * high half in EDX. Further result n replaces value n of the block.
 *
 * The block is read once, before the call, into the frame (syscall_block.c): what is here
 * reads and writes the kernel's copy, and a task that changes its block while the kernel
 * works on the call changes nothing. user_syscall.h is the Ring-3 half.
 *
 * The frame is addressed by slot, in units of one saved register, so that struct
 * trapframe stays an incomplete type for the syscall layer. idt.h, which defines the
 * struct, checks the slots against it. */
struct trapframe;

enum x86_frame_slot {
    X86_FRAME_VALUES = 0,  /* four of them, two slots each */
    X86_FRAME_RESULTS = 8,
    X86_FRAME_EDX = 14,
    X86_FRAME_EAX = 16,
};

static inline uint64_t x86_pair_read(const struct trapframe *tf, unsigned low, unsigned high) {
    const uint32_t *slots = (const uint32_t *)tf;
    return (uint64_t)slots[high] << 32 | slots[low];
}

static inline void x86_pair_write(struct trapframe *tf, unsigned low, unsigned high, uint64_t value) {
    uint32_t *slots = (uint32_t *)tf;
    slots[low] = (uint32_t)value;
    slots[high] = (uint32_t)(value >> 32);
}

static inline uint64_t arch_syscall_number(const struct trapframe *tf) {
    return ((const uint32_t *)tf)[X86_FRAME_EAX];
}

static inline uint64_t arch_syscall_arg(const struct trapframe *tf, unsigned index) {
    return index < 4 ? x86_pair_read(tf, X86_FRAME_VALUES + 2 * index, X86_FRAME_VALUES + 2 * index + 1) : 0;
}

static inline void arch_syscall_return(struct trapframe *tf, uint64_t value) {
    x86_pair_write(tf, X86_FRAME_EAX, X86_FRAME_EDX, value);
}

static inline uint64_t arch_syscall_result(const struct trapframe *tf) {
    return x86_pair_read(tf, X86_FRAME_EAX, X86_FRAME_EDX);
}

static inline void arch_syscall_return_extra(struct trapframe *tf, unsigned index, uint64_t value) {
    if (index < 1 || index > 3) return;
    x86_pair_write(tf, X86_FRAME_VALUES + 2 * index, X86_FRAME_VALUES + 2 * index + 1, value);
    ((uint32_t *)tf)[X86_FRAME_RESULTS] |= 1U << index;
}

#endif /* !_ARCH_X86_32_SYSCALL_FRAME_ARCH_H_ */
