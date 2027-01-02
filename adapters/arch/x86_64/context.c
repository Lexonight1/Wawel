#include "context.h"
#include "gdt.h"
#include "idt.h"

extern void resume_trapframe(uint64_t tf_rsp);

uint64_t arch_init_user_context(uint64_t kstack_top, uint64_t entry_vaddr, uint64_t user_stack_top) {
    uint64_t tf_addr = kstack_top - sizeof(struct trapframe);
    struct trapframe *tf = (struct trapframe *)(uintptr_t)tf_addr;
    *tf = (struct trapframe){0};
    tf->rip    = entry_vaddr;
    tf->cs     = USER_CS;
    tf->rflags = 0x202; /* IF=1 (interrupts enabled in Ring 3) */
    /* The entry is a C function and is entered as if called: its return address is at the
     * stack pointer, 8 bytes below a multiple of 16. A function that aligns its stack
     * copies that address, and with nothing there it read past the top of the page. */
    tf->rsp    = user_stack_top - sizeof(uint64_t);
    tf->ss     = USER_DS;
    return tf_addr;
}

void arch_set_kernel_stack(uint64_t kstack_top) {
    tss_set_rsp0(kstack_top);
}

void arch_enter_user_context(uint64_t tf_rsp) {
    resume_trapframe(tf_rsp);
}

void arch_halt_forever(void) {
    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}
