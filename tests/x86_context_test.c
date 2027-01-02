/* The registers a task of the 64-bit PC begins with (adapters/arch/x86_64/context.c). A
 * program's entry is a C function, compiled to be called: the compiler counts on what the
 * calling convention says of the stack at that moment. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../adapters/arch/x86_64/context.c"

void tss_set_rsp0(uint64_t rsp0) { (void)rsp0; }
void resume_trapframe(uint64_t frame) { (void)frame; }

int main(void) {
    static uint8_t kernel_stack[4096] __attribute__((aligned(16)));
    const uint64_t top = (uint64_t)(uintptr_t)(kernel_stack + sizeof(kernel_stack));
    const uint64_t user_top = 0x50001000;
    memset(kernel_stack, 0xA5, sizeof(kernel_stack)); /* another task's, before */

    uint64_t saved = arch_init_user_context(top, 0x40001234, user_top);
    assert(saved == top - sizeof(struct trapframe));
    const struct trapframe *tf = (const struct trapframe *)(uintptr_t)saved;
    assert(tf->rip == 0x40001234 && tf->cs == USER_CS && tf->ss == USER_DS && tf->rflags == 0x202);

    /* The return address of a call lies at the stack pointer, on the task's own page, and
     * above it the stack is aligned to 16 bytes. */
    assert(tf->rsp + 8 <= user_top && tf->rsp >= user_top - 64);
    assert((tf->rsp + 8) % 16 == 0);

    /* Nothing of whoever had the kernel stack before is in a register. */
    struct trapframe expected = {0};
    expected.rip = tf->rip; expected.cs = tf->cs; expected.rflags = tf->rflags;
    expected.rsp = tf->rsp; expected.ss = tf->ss;
    assert(!memcmp(tf, &expected, sizeof(expected)));
    puts("x86 context tests passed");
    return 0;
}
