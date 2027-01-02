/* Where every trap arrives (stvec), and how a CPU gets back out: to a task, to the code
 * it interrupted, or to its idle loop.
 *
 * Entry. A task's registers are all its own, tp included, so on the way in there is
 * nothing to stand on but sscratch: it holds this CPU's structure while a task runs and
 * 0 while the kernel does (cpu_local.h). Swapping it with tp tells the two apart. From
 * a task, the frame goes on top of that task's kernel stack; from the kernel, which
 * only its idle loop and its own faults can be, it goes on the stack in use.
 *
 * Exit, as on every architecture of this kernel: riscv_trap() returns the frame to
 * resume or 0 for "nothing to run". The CPU moves to that frame's stack, or to its idle
 * stack, and only then gives up the kernel lock (riscv_trap_complete()), because until
 * then it still stands on the stack of the task it left. */
#include "frame_layout.h"

    .option norelax

/* Every register of the interrupted code that the entry has not needed yet: all but sp
 * (x2) and tp (x4). */
.macro FRAME_REGISTERS op
    \op     x1, FRAME_X(1)(sp)
    \op     x3, FRAME_X(3)(sp)
    .irp n, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31
    \op     x\n, FRAME_X(\n)(sp)
    .endr
.endm

    .section .text, "ax"
    .balign 4
    .globl riscv_trap_entry
riscv_trap_entry:
    csrrw   tp, sscratch, tp
    bnez    tp, 1f
    /* From the kernel: the swap put its tp into sscratch and 0 into tp. */
    csrr    tp, sscratch
    STORE   sp, CPU_SCRATCH(tp)
    addi    sp, sp, -FRAME_SIZE
    j       2f
1:  /* From a task: tp is this CPU's structure now, and sscratch holds the task's tp. */
    STORE   sp, CPU_SCRATCH(tp)
    LOAD    sp, CPU_KERNEL_SP(tp)
    addi    sp, sp, -FRAME_SIZE
2:  FRAME_REGISTERS STORE
    LOAD    t0, CPU_SCRATCH(tp)
    STORE   t0, FRAME_X(2)(sp)          /* the interrupted sp */
    csrrw   t0, sscratch, zero          /* the interrupted tp; and the kernel runs with sscratch 0 */
    STORE   t0, FRAME_X(4)(sp)
    csrr    t0, sepc
    STORE   t0, FRAME_SEPC(sp)
    csrr    t0, sstatus
    STORE   t0, FRAME_SSTATUS(sp)

    mv      a0, sp
    call    riscv_trap
    beqz    a0, 3f
    andi    t0, a0, FRAME_NO_LOCK
    bnez    t0, 4f
    mv      sp, a0
    call    riscv_trap_complete

/* Resume the frame sp points at. */
riscv_resume_frame:
    LOAD    t0, FRAME_SSTATUS(sp)
    csrw    sstatus, t0
    LOAD    t1, FRAME_SEPC(sp)
    csrw    sepc, t1
    andi    t0, t0, SSTATUS_SPP_BIT
    bnez    t0, 1f
    csrw    sscratch, tp                /* back to a task: leave this CPU's structure for the next trap */
1:  FRAME_REGISTERS LOAD
    LOAD    tp, FRAME_X(4)(sp)
    LOAD    sp, FRAME_X(2)(sp)
    sret

4:  /* The kernel lock was never taken: resume the frame, with the mark taken off. */
    addi    sp, a0, -FRAME_NO_LOCK
    j       riscv_resume_frame

3:  /* Nothing to run. */
    call    arch_cpu_idle_stack_top
    mv      sp, a0
    call    riscv_trap_complete
/* Wait for an interrupt, with interrupts on. One taken here never comes back here: it
 * leaves through a task's frame or starts this loop afresh. */
riscv_idle_loop:
    csrsi   sstatus, SSTATUS_SIE_BIT
    wfi
    j       riscv_idle_loop

/* void arch_enter_user_context(uint64_t frame): start running the task whose frame this is. */
    .globl arch_enter_user_context
arch_enter_user_context:
    mv      sp, a0
    j       riscv_resume_frame

/* void arch_enter_idle(uint64_t stack_top): this CPU has no task. */
    .globl arch_enter_idle
arch_enter_idle:
    mv      sp, a0
    j       riscv_idle_loop
