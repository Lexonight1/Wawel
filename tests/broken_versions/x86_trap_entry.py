"""Broken versions of the PC's trap entry, in both CPU modes.

Run it: python3 tests/broken_versions.py tests/broken_versions/x86_trap_entry.py"""
TARGET = "test-x86-trap-entry"
L = 'adapters/arch/x86_64/trap_entry.S'
P = 'adapters/arch/x86_32/trap_entry.S'
BROKEN = [
    (L, 'the kernel runs on the GS a program left', '    mov gs, eax\n', ''),
    (L, 'GS is given the descriptor of the data segment', 'CPU_DATA equ 0x38', 'CPU_DATA equ 0x10'),
    (L, 'only the direction flag is cleared', '    popfq\n', '    add rsp, 8\n    cld\n'),
    (L, 'no flag is cleared', '    popfq\n', '    add rsp, 8\n'),
    (L, 'AC is set for the kernel', '    push 2                  ;', '    push 0x40002            ;'),
    (L, 'two registers change places', '    pop r9\n    pop r8\n', '    pop r8\n    pop r9\n'),
    (L, 'RAX is taken before it is saved', 'trap_common:\n    push rax\n', 'trap_common:\n    mov eax, CPU_DATA\n    push rax\n'),
    (L, 'the lock is given up by a trap that never took it', '    je .unlocked\n', ''),
    (P, 'the kernel runs on the GS a program left', '    mov gs, ax\n', ''),
    (P, 'GS is given the descriptor of the data segment', 'CPU_DATA    equ 0x30', 'CPU_DATA    equ 0x10'),
    (P, 'the kernel runs on the DS a program left', '    mov ds, ax\n', ''),
    (P, 'the kernel runs on the ES a program left', '    mov es, ax\n', ''),
    (P, 'FS is left as it was', '    mov fs, ax\n', ''),
    (P, 'only the direction flag is cleared', '    popfd\n', '    add esp, 4\n    cld\n'),
    (P, 'no flag is cleared', '    popfd\n', '    add esp, 4\n'),
    (P, 'results are given that were not asked for', '    push dword 0            ; results', '    push dword 2            ; results'),
    (P, 'the C half finds its stack out of line', '    sub esp, 12\n', '    sub esp, 8\n'),
    (P, 'the lock is given up by a trap that never took it', '    je .unlocked\n', ''),
]
