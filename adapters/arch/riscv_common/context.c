#include "context.h"
#include "cpu_local.h"
#include "csr.h"
#include "frame.h"

/* A new task's first frame, on top of its kernel stack: every register zero but the stack
 * pointer, and a status that returns to user mode with interrupts on. The rest of the
 * status register is kept as this CPU has it (the width of user mode, among others), but
 * for the floating-point registers: they are on here if the task that spawns has them. */
uint64_t arch_init_user_context(uint64_t kstack_top, uint64_t entry_vaddr, uint64_t user_stack_top) {
    struct trapframe *tf = (struct trapframe *)(uintptr_t)(kstack_top - sizeof(struct trapframe));
    *tf = (struct trapframe){
        .sp = user_stack_top,
        .sepc = entry_vaddr,
        .sstatus = (csr_read(sstatus) & ~(SSTATUS_SPP | SSTATUS_SIE | SSTATUS_SUM | SSTATUS_FS | SSTATUS_VS)) |
                   SSTATUS_SPIE,
    };
    return (uint64_t)(uintptr_t)tf;
}

/* Where the next trap from user mode on this CPU builds its frame. */
void arch_set_kernel_stack(uint64_t kstack_top) {
    riscv_this_cpu()->kernel_sp = kstack_top;
}
