"""Broken versions of what a task of the PC begins with, in both sizes.

Run it: python3 tests/broken_versions.py tests/broken_versions/x86_context.py"""
TARGET = "test-x86-context"
C = 'adapters/arch/x86_64/context.c'
C32 = 'adapters/arch/x86_32/context.c'
BROKEN = [
    (C, 'the stack pointer is the top of the page',
     'user_stack_top - sizeof(uint64_t);', 'user_stack_top;'),
    (C, 'the stack is aligned where the return address is',
     'user_stack_top - sizeof(uint64_t);', 'user_stack_top - 2 * sizeof(uint64_t);'),
    (C, 'the registers are what the last task left',
     '    *tf = (struct trapframe){0};\n', ''),
    (C, 'a task runs with interrupts off',
     '0x202;', '0x2;'),
    (C, "a task's stack is the kernel's segment",
     '= USER_DS;', '= 0x10;'),
    (C32, '32 bits: the stack pointer is the top of the page',
     '(uint32_t)user_stack_top - 4 * sizeof(uint32_t) - sizeof(uint32_t);', '(uint32_t)user_stack_top;'),
    (C32, '32 bits: no room for arguments above the return address',
     '(uint32_t)user_stack_top - 4 * sizeof(uint32_t) - sizeof(uint32_t);', '(uint32_t)user_stack_top - sizeof(uint32_t);'),
    (C32, '32 bits: the stack is aligned where the return address is',
     '4 * sizeof(uint32_t) - sizeof(uint32_t);', '4 * sizeof(uint32_t);'),
    (C32, '32 bits: the registers are what the last task left',
     '    *tf = (struct trapframe){0};\n', ''),
    (C32, '32 bits: a task runs with interrupts off', '0x202;', '0x2;'),
    (C32, '32 bits: a task has the ports', '0x202;', '0x3202;'),
    (C32, "32 bits: a task runs as the kernel", '= USER_CS;', '= 0x08;'),
    (C32, "32 bits: the next trap's stack is not told", '    tss_set_kernel_stack(kstack_top);\n', '    (void)kstack_top;\n'),
]
