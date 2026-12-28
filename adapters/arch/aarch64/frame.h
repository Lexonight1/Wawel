#ifndef _ARCH_AARCH64_FRAME_H_
#define _ARCH_AARCH64_FRAME_H_

#include <stddef.h>
#include <stdint.h>
#include "frame_layout.h"
#include "syscall_frame_arch.h"

/* The registers of whatever an exception interrupted: x0 to x30 in order, the stack
 * pointer a task had (SP_EL0; the kernel's own is where the frame lies), then where it
 * was and the state to return with. trap_entry.S fills and empties it. */
struct trapframe {
    uint64_t x[31];
    uint64_t sp;
    uint64_t pc;      /* ELR_EL1 */
    uint64_t pstate;  /* SPSR_EL1 */
};
_Static_assert(sizeof(struct trapframe) == FRAME_SIZE && FRAME_SIZE % 16 == 0, "frame size");
_Static_assert(offsetof(struct trapframe, x[30]) == FRAME_X(30), "x30");
_Static_assert(offsetof(struct trapframe, sp) == FRAME_SP, "sp");
_Static_assert(offsetof(struct trapframe, pc) == FRAME_PC, "pc");
_Static_assert(offsetof(struct trapframe, pstate) == FRAME_PSTATE, "pstate");

/* syscall_frame_arch.h reaches these registers by slot, without the struct. */
#define AARCH64_FRAME_SLOT_IS(slot, index) \
    _Static_assert(offsetof(struct trapframe, x[index]) == (slot) * sizeof(uint64_t), #slot)
AARCH64_FRAME_SLOT_IS(AARCH64_FRAME_X0, 0);
AARCH64_FRAME_SLOT_IS(AARCH64_FRAME_X1, 1);
AARCH64_FRAME_SLOT_IS(AARCH64_FRAME_X2, 2);
AARCH64_FRAME_SLOT_IS(AARCH64_FRAME_X3, 3);
AARCH64_FRAME_SLOT_IS(AARCH64_FRAME_X8, 8);

#endif /* !_ARCH_AARCH64_FRAME_H_ */
