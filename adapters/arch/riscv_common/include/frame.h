#ifndef _ARCH_RISCV_COMMON_FRAME_H_
#define _ARCH_RISCV_COMMON_FRAME_H_

#include <stddef.h>
#include <stdint.h>
#include "frame_layout.h"
#include "syscall_frame_arch.h"

/* The registers of whatever a trap interrupted: x1 to x31 in order, then where it was
 * and the status to return with. trap_entry.S fills and empties it. */
struct trapframe {
    uint64_t ra, sp, gp, tp, t0, t1, t2, s0, s1;
    uint64_t a0, a1, a2, a3, a4, a5, a6, a7;
    uint64_t s2, s3, s4, s5, s6, s7, s8, s9, s10, s11;
    uint64_t t3, t4, t5, t6;
    uint64_t sepc, sstatus;
    uint64_t padding; /* keeps the stack aligned to 16 bytes */
};
_Static_assert(sizeof(struct trapframe) == FRAME_SIZE && FRAME_SIZE % 16 == 0, "frame size");
_Static_assert(offsetof(struct trapframe, ra) == FRAME_X(1), "x1");
_Static_assert(offsetof(struct trapframe, sp) == FRAME_X(2), "x2");
_Static_assert(offsetof(struct trapframe, tp) == FRAME_X(4), "x4");
_Static_assert(offsetof(struct trapframe, a0) == FRAME_X(10), "x10");
_Static_assert(offsetof(struct trapframe, t6) == FRAME_X(31), "x31");
_Static_assert(offsetof(struct trapframe, sepc) == FRAME_SEPC, "sepc");
_Static_assert(offsetof(struct trapframe, sstatus) == FRAME_SSTATUS, "sstatus");

/* syscall_frame_arch.h reaches these registers by slot, without the struct. */
#define RISCV_FRAME_SLOT_IS(slot, field) \
    _Static_assert(offsetof(struct trapframe, field) == (slot) * sizeof(uint64_t), #field)
RISCV_FRAME_SLOT_IS(RISCV_FRAME_A0, a0);
RISCV_FRAME_SLOT_IS(RISCV_FRAME_A1, a1);
RISCV_FRAME_SLOT_IS(RISCV_FRAME_A2, a2);
RISCV_FRAME_SLOT_IS(RISCV_FRAME_A3, a3);
RISCV_FRAME_SLOT_IS(RISCV_FRAME_A7, a7);

#endif /* !_ARCH_RISCV_COMMON_FRAME_H_ */
