#include "context.h"
#include "gdt.h"
#include "idt.h"

extern void resume_trapframe(uint64_t frame);

uint64_t arch_init_user_context(uint64_t kstack_top, uint64_t entry_vaddr, uint64_t user_stack_top) {
    uint64_t frame = kstack_top - sizeof(struct trapframe);
    struct trapframe *tf = (struct trapframe *)(uintptr_t)frame;
    *tf = (struct trapframe){0};
    tf->eip    = (uint32_t)entry_vaddr;
    tf->cs     = USER_CS;
    tf->eflags = 0x202; /* IF=1 (interrupts enabled in Ring 3) */
    /* The entry is a C function and is entered as if called: its return address is at the
     * stack pointer, 4 bytes below a multiple of 16. In this calling convention arguments
     * lie above that, so there is room for four, and what a program reads there is the 0
     * of an unused stack, as it is in a register on the other machines. */
    tf->esp    = (uint32_t)user_stack_top - 4 * sizeof(uint32_t) - sizeof(uint32_t);
    tf->ss     = USER_DS;
    return frame;
}

void arch_set_kernel_stack(uint64_t kstack_top) {
    tss_set_kernel_stack(kstack_top);
}

void arch_enter_user_context(uint64_t frame) {
    resume_trapframe(frame);
}

void arch_halt_forever(void) {
    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}
