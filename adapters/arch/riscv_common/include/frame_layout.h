#ifndef _ARCH_RISCV_COMMON_FRAME_LAYOUT_H_
#define _ARCH_RISCV_COMMON_FRAME_LAYOUT_H_

/* Where trap_entry.S finds things, as plain numbers an assembly file can use. frame.h and
 * cpu_local.h hold the structures and check each number against them. */

#include "size_arch.h"

/* struct trapframe, in registers: xN is number N - 1, then sepc and sstatus, padded so
 * that the stack stays aligned to 16 bytes. */
#define FRAME_X(n)     (((n) - 1) * WORD)
#define FRAME_SEPC     (31 * WORD)
#define FRAME_SSTATUS  (32 * WORD)
#define FRAME_SIZE     ((33 * WORD + 15) / 16 * 16)

/* struct riscv_cpu */
#define CPU_KERNEL_SP  0
#define CPU_SCRATCH    (1 * WORD)
#define CPU_IDLE_STACK (2 * WORD)

/* riscv_trap() marks the frame it returns with this bit when it did not take the kernel
 * lock: the frame is resumed as it is, with no lock to give up. A frame is aligned to 16
 * bytes, so the bit is free. */
#define FRAME_NO_LOCK  1

#define SSTATUS_SIE_BIT 0x2    /* interrupts enabled in supervisor mode */
#define SSTATUS_SPP_BIT 0x100  /* the trap came from supervisor mode */

#endif /* !_ARCH_RISCV_COMMON_FRAME_LAYOUT_H_ */
