#ifndef _ARCH_NEWCPU_SIZE_SYSCALL_FRAME_ARCH_H_
#define _ARCH_NEWCPU_SIZE_SYSCALL_FRAME_ARCH_H_

#include <stdint.h>

/* The kernel's half of the syscall convention (ports/outbound/syscall_frame.h), inline
 * because every syscall goes through it. Say here which register carries what:
 *
 *   the number; four arguments; the result; three further results.
 *
 * All are 64 bits wide on every machine: where a register has 32, each takes two. A
 * further result may share a register with an argument, since the syscall layer reads its
 * arguments first. ecall_arch.h is the program's half of the same convention.
 *
 * The frame is addressed by slot, in units of one saved register, so that struct
 * trapframe stays an incomplete type here. frame.h checks every slot against it. */
struct trapframe;

static inline uint64_t arch_syscall_number(const struct trapframe *tf) {
#error "blank"
    return 0;
}

static inline uint64_t arch_syscall_arg(const struct trapframe *tf, unsigned index) {
#error "blank: index 0 to 3, and 0 for any other"
    return 0;
}

static inline void arch_syscall_return(struct trapframe *tf, uint64_t value) {
#error "blank"
}

static inline uint64_t arch_syscall_result(const struct trapframe *tf) {
#error "blank: what arch_syscall_return() wrote"
    return 0;
}

static inline void arch_syscall_return_extra(struct trapframe *tf, unsigned index, uint64_t value) {
#error "blank: index 1 to 3, and nothing for any other"
}

#endif /* !_ARCH_NEWCPU_SIZE_SYSCALL_FRAME_ARCH_H_ */
