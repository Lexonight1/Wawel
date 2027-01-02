#ifndef _PORTS_OUTBOUND_FPU_H_
#define _PORTS_OUTBOUND_FPU_H_

#include <stdbool.h>
#include <stdint.h>

/* The CPU's floating-point and vector registers, which a task has only once it has used
 * them. They are off for a task until then: its first such instruction is a trap
 * (exo_fpu_first_use(), ports/inbound/trap_policy.h), and from there on its registers
 * are saved and loaded whenever it leaves a CPU or is put on one. The scheduler decides
 * when (core/sched/sched.c); the machine does it. The kernel itself never uses them.
 *
 * Between two tasks the registers are off and hold nothing of either. Off alone is not
 * enough: a CPU may go on with an instruction it will refuse, on what the registers
 * hold, and leave a trace of it (CVE-2018-3665).
 *
 * Every CPU has them off before it runs its first task. `slot` is a task's place in the
 * scheduler's table, where the machine keeps one set of registers for each. */
struct trapframe;

/* The task this CPU runs, whose saved frame is `tf`, has the registers from now on, as a
 * new program is to find them. False if this CPU has none: nothing was changed. */
bool arch_fpu_start(struct trapframe *tf);

/* The task in `slot`, which has the registers, leaves this CPU: keep what is in them,
 * empty them and turn them off. */
void arch_fpu_save(uint32_t slot);

/* The task in `slot` is put on this CPU again: turn the registers on, with what
 * arch_fpu_save() kept for it. */
void arch_fpu_load(uint32_t slot);

#endif /* !_PORTS_OUTBOUND_FPU_H_ */
