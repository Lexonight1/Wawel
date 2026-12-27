#include <assert.h>
#include <stdio.h>
#include "syscall_frame.h"
#include "idt.h"

/* The register convention the Ring-3 SDK (exo_user.h) and the kernel must agree on. */
int main(void) {
    struct trapframe tf = {.rax = 1, .rdi = 2, .rsi = 3, .rdx = 4, .r10 = 5, .r8 = 6, .r9 = 7};
    assert(arch_syscall_number(&tf) == 1);
    assert(arch_syscall_arg(&tf, 0) == 2 && arch_syscall_arg(&tf, 1) == 3);
    assert(arch_syscall_arg(&tf, 2) == 4 && arch_syscall_arg(&tf, 3) == 5);
    assert(arch_syscall_arg(&tf, ARCH_SYSCALL_ARGS) == 0);

    arch_syscall_return(&tf, 11);
    arch_syscall_return_extra(&tf, 1, 12);
    arch_syscall_return_extra(&tf, 2, 13);
    arch_syscall_return_extra(&tf, 3, 14);
    arch_syscall_return_extra(&tf, 0, 99);
    arch_syscall_return_extra(&tf, 4, 99);
    assert(tf.rax == 11 && tf.rdx == 12 && tf.r8 == 13 && tf.r9 == 14);
    /* Results leave the other argument registers alone. */
    assert(tf.rdi == 2 && tf.rsi == 3 && tf.r10 == 5);
    puts("syscall frame test passed");
    return 0;
}
