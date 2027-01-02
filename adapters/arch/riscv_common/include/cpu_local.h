#ifndef _ARCH_RISCV_COMMON_CPU_LOCAL_H_
#define _ARCH_RISCV_COMMON_CPU_LOCAL_H_

#include <stddef.h>
#include <stdint.h>
#include "frame_layout.h"

/* What each CPU keeps for itself. In the kernel the tp register points at this CPU's
 * structure. A task has tp for its own use, so while one runs the pointer waits in the
 * sscratch register, which is 0 whenever the kernel runs: the trap entry tells by that
 * where it came from. */
struct riscv_cpu {
    uintptr_t kernel_sp;      /* top of the kernel stack a trap from user mode starts on */
    uintptr_t scratch;        /* the trap entry's: the interrupted stack pointer */
    uintptr_t idle_stack_top; /* where this CPU waits when it has no task */
    uintptr_t hart;           /* the firmware's name for this CPU */
    uint32_t index;          /* this CPU's number, from 0: the boot CPU is 0 */
    uint32_t online;         /* set by the CPU itself once it can take interrupts */
    uint32_t ipi_reasons;    /* why other CPUs interrupted this one: a bit for each enum exo_ipi */
};
_Static_assert(offsetof(struct riscv_cpu, kernel_sp) == CPU_KERNEL_SP, "kernel_sp");
_Static_assert(offsetof(struct riscv_cpu, scratch) == CPU_SCRATCH, "scratch");
_Static_assert(offsetof(struct riscv_cpu, idle_stack_top) == CPU_IDLE_STACK, "idle_stack_top");

extern struct riscv_cpu riscv_cpus[];

static inline struct riscv_cpu *riscv_this_cpu(void) {
    register struct riscv_cpu *tp __asm__("tp");
    return tp;
}

#endif /* !_ARCH_RISCV_COMMON_CPU_LOCAL_H_ */
