/* The registers a task of the 32-bit PC begins with (adapters/arch/x86_32/context.c). A
 * program's entry is a C function, compiled to be called: the compiler counts on what the
 * calling convention says of the stack at that moment. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../adapters/arch/x86_32/context.c"

static uint64_t stack_told, resumed;
void tss_set_kernel_stack(uint64_t top) { stack_told = top; }
void resume_trapframe(uint64_t frame) { resumed = frame; }

int main(void) {
    static uint8_t kernel_stack[4096] __attribute__((aligned(16)));
    const uint64_t top = (uintptr_t)(kernel_stack + sizeof(kernel_stack));
    const uint32_t user_top = 0x50001000;
    memset(kernel_stack, 0xA5, sizeof(kernel_stack)); /* another task's, before */

    uint64_t saved = arch_init_user_context(top, 0x40001234, user_top);
    assert(saved == top - sizeof(struct trapframe));
    const struct trapframe *tf = (const struct trapframe *)(uintptr_t)saved;
    /* In user mode, with interrupts on and no port or flag open. */
    assert(tf->eip == 0x40001234 && tf->cs == USER_CS && tf->ss == USER_DS && tf->eflags == 0x202);

    /* The return address of a call lies at the stack pointer, on the task's own page; above
     * it the stack is aligned to 16 bytes, with room for the arguments a function may look
     * for there. */
    assert(tf->esp >= user_top - 64 && tf->esp + 4 + 4 * 4 <= user_top);
    assert((tf->esp + 4) % 16 == 0);

    /* Nothing of whoever had the kernel stack before is in a register or waiting to be
     * given as a result. */
    struct trapframe expected = {0};
    expected.eip = tf->eip; expected.cs = tf->cs; expected.eflags = tf->eflags;
    expected.esp = tf->esp; expected.ss = tf->ss;
    assert(!memcmp(tf, &expected, sizeof(expected)));

    arch_set_kernel_stack(0x00345000);
    arch_enter_user_context(saved);
    assert(stack_told == 0x00345000 && resumed == saved);
    puts("32-bit x86 context tests passed");
    return 0;
}
