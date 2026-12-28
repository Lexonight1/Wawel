#ifndef _ARCH_AARCH64_CPU_LOCAL_H_
#define _ARCH_AARCH64_CPU_LOCAL_H_

#include <stddef.h>
#include <stdint.h>
#include "frame_layout.h"
#include "sysreg.h"

/* What each CPU keeps for itself. TPIDR_EL1, a register only the kernel can reach,
 * points at this CPU's structure (entry.S sets it). */
struct aarch64_cpu {
    uint64_t kernel_sp;      /* top of the kernel stack of the task this CPU runs */
    uint64_t idle_stack_top; /* where this CPU waits when it has no task */
    uint64_t name;           /* the device tree's name for this CPU, which the firmware starts it by */
    uint32_t index;          /* this CPU's number, from 0: the boot CPU is 0 */
    uint32_t online;         /* set by the CPU itself once it can take interrupts */
    uint32_t gic_mask;       /* this CPU as the interrupt controller names it: one bit */
};
_Static_assert(offsetof(struct aarch64_cpu, idle_stack_top) == CPU_IDLE_STACK, "idle_stack_top");

extern struct aarch64_cpu aarch64_cpus[];

static inline struct aarch64_cpu *aarch64_this_cpu(void) {
    return (struct aarch64_cpu *)(uintptr_t)sysreg_read(TPIDR_EL1);
}

#endif /* !_ARCH_AARCH64_CPU_LOCAL_H_ */
