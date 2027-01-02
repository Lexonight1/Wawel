"""Broken versions of the PC's floating-point registers: what is kept for a task, and what
the next one finds. FNINIT in empty_registers() is not tried: without it only an AMD CPU
keeps the last task's x87 addresses, and on an Intel one, as where this list was written,
the test passes.

Run it: python3 tests/broken_versions.py tests/broken_versions/x86_fpu.py"""
TARGET = "test-x86-fpu"
F = 'adapters/arch/x86_common/fpu.c'
BROKEN = [
    (F, "a first use finds what the last task left",
     '    x86_fpu_on();\n    empty_registers();\n    return true;', '    x86_fpu_on();\n    return true;'),
    (F, "a first use leaves the registers off",
     '    x86_fpu_on();\n    empty_registers();\n    return true;', '    empty_registers();\n    return true;'),
    (F, "a task that leaves, leaves its registers",
     '    empty_registers();\n    x86_fpu_off();', '    x86_fpu_off();'),
    (F, "a task that leaves, leaves the registers on",
     '    empty_registers();\n    x86_fpu_off();', '    empty_registers();'),
    (F, "only the x87 is emptied", '"fninit; " X86_FXRSTOR " %0" : : "m"(new_program)', '"fninit"'),
    (F, "a new program has its exceptions unmasked", '.control = 0x037F, .mxcsr = 0x1F80', '.control = 0x037F'),
    (F, "a new program has the x87 at another precision", '.control = 0x037F', '.control = 0x027F'),
    (F, "one place for every task's registers", '"=m"(kept[slot])', '"=m"(kept[slot * 0])'),
    (F, "a task is given the registers turned off",
     '    x86_fpu_on();\n    __asm__ volatile (X86_FXRSTOR', '    __asm__ volatile (X86_FXRSTOR'),
    (F, "a task is given another's registers", '"m"(kept[slot])', '"m"(kept[(slot + 1) % MAX_TASKS])'),
]
