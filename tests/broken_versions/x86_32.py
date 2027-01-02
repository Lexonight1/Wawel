"""Broken versions of the 32-bit PC's syscall convention, both halves of it, and of its
segment descriptors.

Run it: python3 tests/broken_versions.py tests/broken_versions/x86_32.py"""
TARGET = "test-x86-32"
K = 'adapters/arch/x86_32/syscall_block.c'
F = 'adapters/arch/x86_32/include/syscall_frame_arch.h'
U = 'adapters/arch/x86_32/include/user_syscall.h'
G = 'adapters/arch/x86_32/gdt.c'
H = 'adapters/arch/x86_32/include/gdt.h'
BROKEN = [
    (K, "a block is read wherever it is",
     '    if (!block_is_the_tasks(tf)) {\n        *fault = block_fault(tf);\n        return false;\n    }\n', ''),
    (K, 'a block that can only be read will do',
     'BLOCK_BYTES, true);', 'BLOCK_BYTES, false);'),
    (K, 'only the first value is asked about', 'tf->ecx, BLOCK_BYTES, true);', 'tf->ecx, 8, true);'),
    (K, 'a call without arguments has what lay on the stack',
     '    for (unsigned i = 0; i < 8; i++) tf->values[i] = 0;\n', ''),
    (K, 'a call without arguments is a fault', '    if (!tf->ecx) return true;\n', ''),
    (K, 'three arguments arrive', 'exo_copy_from_user(tf->values, tf->ecx, BLOCK_BYTES);',
     'exo_copy_from_user(tf->values, tf->ecx, BLOCK_BYTES - 8);'),
    (K, 'results are written wherever the block is', '        if (block_is_the_tasks(tf)) {', '        if (tf->ecx) {'),
    (K, 'results are written to address 0 up', '        if (block_is_the_tasks(tf)) {', '        if (!tf->ecx || block_is_the_tasks(tf)) {'),
    (K, 'results are never given', '        if (!results) break;\n', '        break;\n'),
    (K, 'results are given at every trap from then on', '        tf->results = 0;\n', ''),
    (K, 'every value is written back', 'if (results & 1U << i)', 'if (1)'),
    (K, 'a result lands one value further', 'tf->ecx + i * sizeof(uint64_t)', 'tf->ecx + (i + 1) * sizeof(uint64_t)'),
    (K, 'half of a result is given', '&tf->values[2 * i], sizeof(uint64_t));', '&tf->values[2 * i], sizeof(uint32_t));'),
    (K, 'a task whose block is gone goes on',
     '        frame = exo_user_fault(tf, &fault);\n', '        (void)fault;\n        break;\n'),
    (K, 'what runs instead is not given its results',
     '        frame = exo_user_fault(tf, &fault);\n', '        return exo_user_fault(tf, &fault);\n'),
    (K, 'the fault names no address', '        .has_address = true,\n', ''),
    (F, 'the result keeps its lower half', 'x86_pair_write(tf, X86_FRAME_EAX, X86_FRAME_EDX, value);',
     '((uint32_t *)tf)[X86_FRAME_EAX] = (uint32_t)value;'),
    (F, 'the halves of an argument are swapped', '(uint64_t)slots[high] << 32 | slots[low]', '(uint64_t)slots[low] << 32 | slots[high]'),
    (F, 'a fifth argument is read from beyond the block', 'return index < 4 ?', 'return index < 5 ?'),
    (F, 'further results are not noted', '    ((uint32_t *)tf)[X86_FRAME_RESULTS] |= 1U << index;\n', ''),
    (F, 'the last further result wipes out the others', 'X86_FRAME_RESULTS] |=', 'X86_FRAME_RESULTS] ='),
    (F, 'a further result of no number is taken', 'if (index < 1 || index > 3) return;', 'if (index > 31) return;'),
    (U, "the result's upper half is lost", '    return result;\n}\n\nstatic inline uint64_t exo_syscall0', '    return (uint32_t)result;\n}\n\nstatic inline uint64_t exo_syscall0'),
    (U, 'the fourth argument is lost', '{a0, a1, a2, a3};', '{a0, a1, a2, 0};'),
    (U, 'two arguments are swapped', 'exo_syscall4(number, a0, a1, a2, 0)', 'exo_syscall4(number, a0, a2, a1, 0)'),
    (U, 'further results begin at the argument', 'extra[i] = block[i + 1];', 'extra[i] = block[i];'),
    (U, 'the compiler is not told that the block is read and written', ', "c"(block) : "memory");', ', "c"(block));'),
    (G, 'every port is open to every task', '.iopb_offset = sizeof(struct tss32),', '.iopb_offset = 0,'),
    (G, "a trap's stack is the code segment", '.ss0 = GDT_KERNEL_DATA,', '.ss0 = GDT_KERNEL_CODE,'),
    (G, 'the first trap has no stack', '        .esp0 = (uint32_t)kernel_stack_top,\n', ''),
    (G, "a task's code segment is the kernel's", '#define USER_CODE   0xFA', '#define USER_CODE   0x9A'),
    (G, "a task's data segment is the kernel's", '#define USER_DATA   0xF2', '#define USER_DATA   0x92'),
    (G, "the kernel's data is a task's", '#define KERNEL_DATA 0x92', '#define KERNEL_DATA 0xF2'),
    (G, 'the task state is in use already', '#define TSS_FREE    0x89', '#define TSS_FREE    0x8B'),
    (G, "a base's top byte is lost", '        .base_high = (uint8_t)(base >> 24),\n', ''),
    (G, "a base's middle byte is lost", '        .base_mid = (uint8_t)(base >> 16),\n', ''),
    (G, "a limit's top is lost", 'flags << 4 | (limit >> 16 & 0xF)', 'flags << 4'),
    (G, 'GS still has the descriptor of before', '    gdt_reload_gs();\n', ''),
    (G, "every CPU has the first one's trap stack", 'tss[cpu_idx].esp0 = (uint32_t)kernel_stack_top;', 'tss[0].esp0 = (uint32_t)kernel_stack_top;'),
    (G, 'a CPU beyond the last is taken', '    if (cpu_idx >= EXO_MAX_CPUS) return;\n', '    cpu_idx %= EXO_MAX_CPUS;\n'),
    (H, 'the user selectors ask for no rights', '#define USER_DS (GDT_USER_DATA | 3)', '#define USER_DS GDT_USER_DATA'),
]
