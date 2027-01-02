/* Where every trap arrives, and how a CPU gets back out: to a task, to the code it
 * interrupted, or to its idle loop. */
#include "frame_layout.h"

    .section .text, "ax"
    .balign 16
/* Entry. From a task the frame goes on top of that task's kernel stack (CPU_KERNEL_SP of
 * this CPU's structure); from the kernel, which only its idle loop and its own faults can
 * be, on the stack in use. A task's registers are all its own, so what tells the two apart
 * and where this CPU's structure is found must come from a register tasks cannot write. */
    .globl newcpu_trap_entry
newcpu_trap_entry:
#error "blank: every register into a struct trapframe (frame_layout.h), then newcpu_trap(frame)"

/* Exit, the same on every architecture. newcpu_trap() has returned
 *   a frame                  move to it, newcpu_trap_complete(), resume it;
 *   a frame + FRAME_NO_LOCK  resume it, mark taken off, with no lock to give up;
 *   0                        move to arch_cpu_idle_stack_top(), newcpu_trap_complete(), idle.
 * The stack is left before the lock is given up, because until then this CPU still stands on
 * the stack of the task it left. */
#error "blank: the three ways out"

/* void arch_enter_user_context(uint64_t frame): start running the task whose frame this is.
 * On a CPU of 32 bits the argument has two registers. */
    .globl arch_enter_user_context
arch_enter_user_context:
#error "blank: resume that frame"

/* void arch_enter_idle(uint64_t stack_top): this CPU has no task. It waits for an interrupt,
 * with interrupts on. One taken there never comes back there: it leaves through a task's
 * frame or starts the loop afresh. */
    .globl arch_enter_idle
arch_enter_idle:
#error "blank: to that stack, and the loop"
