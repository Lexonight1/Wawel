#ifndef _ARCH_NEWCPU_COMMON_FRAME_H_
#define _ARCH_NEWCPU_COMMON_FRAME_H_

#include <stddef.h>
#include <stdint.h>
#include "frame_layout.h"
#include "syscall_frame_arch.h"

/* The registers of whatever a trap interrupted, then where it was and the status to return
 * with. trap_entry.S fills and empties it. */
struct trapframe {
    uintptr_t r[FRAME_REGISTERS];
    uintptr_t pc, status;
} __attribute__((aligned(16)));
_Static_assert(WORD == sizeof(uintptr_t), "size_arch.h is another machine's");
_Static_assert(sizeof(struct trapframe) == FRAME_SIZE, "frame size");
_Static_assert(offsetof(struct trapframe, pc) == FRAME_PC, "pc");
_Static_assert(offsetof(struct trapframe, status) == FRAME_STATUS, "status");
#error "blank: an assertion for each slot syscall_frame_arch.h takes a register to be in"

#endif /* !_ARCH_NEWCPU_COMMON_FRAME_H_ */
