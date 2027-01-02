#include "context.h"
#include "cpu_local.h"
#include "frame.h"

/* A new task's first frame, on top of its kernel stack: every register zero but its stack
 * pointer, and a status that returns to user mode with interrupts on and the
 * floating-point registers off. This CPU's own status is no model for the last: the
 * registers are on here if the task that spawns has them. */
uint64_t arch_init_user_context(uint64_t kstack_top, uint64_t entry_vaddr, uint64_t user_stack_top) {
    struct trapframe *tf = (struct trapframe *)(uintptr_t)(kstack_top - sizeof(struct trapframe));
    *tf = (struct trapframe){.pc = entry_vaddr};
#error "blank: tf's stack pointer and status. The program's entry is a C function: where a call leaves something on the stack, put a zero there"
    return (uint64_t)(uintptr_t)tf;
}

/* Where the next trap from user mode on this CPU builds its frame. */
void arch_set_kernel_stack(uint64_t kstack_top) {
    newcpu_this_cpu()->kernel_sp = kstack_top;
}
