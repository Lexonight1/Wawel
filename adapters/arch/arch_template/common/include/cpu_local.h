#ifndef _ARCH_NEWCPU_COMMON_CPU_LOCAL_H_
#define _ARCH_NEWCPU_COMMON_CPU_LOCAL_H_

#include <stddef.h>
#include <stdint.h>
#include "frame_layout.h"

/* What each CPU keeps for itself, and how it finds it. */
struct newcpu_cpu {
    uintptr_t kernel_sp;      /* top of the kernel stack a trap from user mode starts on */
    uintptr_t idle_stack_top; /* where this CPU waits when it has no task */
    uint64_t name;            /* the machine's name for this CPU */
    uint32_t index;           /* this CPU's number, from 0: the boot CPU is 0 */
    uint32_t online;          /* set by the CPU itself once it can take interrupts */
    uint32_t ipi_reasons;     /* why other CPUs interrupted this one: a bit for each enum exo_ipi */
};
_Static_assert(offsetof(struct newcpu_cpu, kernel_sp) == CPU_KERNEL_SP, "kernel_sp");
_Static_assert(offsetof(struct newcpu_cpu, idle_stack_top) == CPU_IDLE_STACK, "idle_stack_top");

extern struct newcpu_cpu newcpu_cpus[];

static inline struct newcpu_cpu *newcpu_this_cpu(void) {
#error "blank: from a register that is the kernel's own while it runs, and that the entry finds again after a task had the CPU"
    return &newcpu_cpus[0];
}

#endif /* !_ARCH_NEWCPU_COMMON_CPU_LOCAL_H_ */
