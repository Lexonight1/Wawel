#ifndef _PORTS_OUTBOUND_CONTEXT_H_
#define _PORTS_OUTBOUND_CONTEXT_H_

#include <stdint.h>

/* Build an initial Ring-3 execution frame on kstack_top and return the saved stack pointer */
uint64_t arch_init_user_context(uint64_t kstack_top, uint64_t entry_vaddr, uint64_t user_stack_top);

/* Point the CPU's privilege-transition stack (e.g. TSS.rsp0) to kstack_top */
void arch_set_kernel_stack(uint64_t kstack_top);

/* Enter userspace by restoring the saved trap/context frame at frame */
void arch_enter_user_context(uint64_t frame);

/* Disable interrupts and halt this CPU for good: a failed boot step, a failed check. */
void arch_halt_forever(void) __attribute__((noreturn));

#endif /* !_PORTS_OUTBOUND_CONTEXT_H_ */
