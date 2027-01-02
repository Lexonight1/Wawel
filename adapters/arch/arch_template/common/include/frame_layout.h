#ifndef _ARCH_NEWCPU_COMMON_FRAME_LAYOUT_H_
#define _ARCH_NEWCPU_COMMON_FRAME_LAYOUT_H_

/* Where trap_entry.S finds things, as plain numbers an assembly file can use. frame.h and
 * cpu_local.h hold the structures and check each number against them. */
#include "size_arch.h"

/* struct trapframe, in registers, padded so that the stack keeps its alignment. */
#error "blank: how many registers a task has besides where it was and its status"
#define FRAME_REGISTERS 31
#define FRAME_R(n)      ((n) * WORD)
#define FRAME_PC        (FRAME_REGISTERS * WORD)
#define FRAME_STATUS    ((FRAME_REGISTERS + 1) * WORD)
#define FRAME_SIZE      (((FRAME_REGISTERS + 2) * WORD + 15) / 16 * 16)

/* struct newcpu_cpu */
#define CPU_KERNEL_SP  0
#define CPU_IDLE_STACK WORD

/* newcpu_trap() marks the frame it returns with this bit when it did not take the kernel
 * lock: the frame is resumed as it is, with no lock to give up. A frame is aligned to 16
 * bytes, so the bit is free. */
#define FRAME_NO_LOCK  1

#endif /* !_ARCH_NEWCPU_COMMON_FRAME_LAYOUT_H_ */
