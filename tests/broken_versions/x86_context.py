"""Broken versions of what a task of the 64-bit PC begins with.

Run it: python3 tests/broken_versions.py tests/broken_versions/x86_context.py"""
TARGET = "test-x86-context"
C = 'adapters/arch/x86_64/context.c'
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
]
