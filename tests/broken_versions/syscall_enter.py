"""Broken versions of the directed yield as the syscall entry handles it.

Run it: python3 tests/broken_versions.py tests/broken_versions/syscall_enter.py"""
TARGET = "test-syscall-enter"
BROKEN = [
    ('ports/inbound/syscall.c', "the giver's result is not in its frame before the switch",
     '        exo_task_t target = (exo_task_t)arch_syscall_arg(tf, 0);\n        arch_syscall_return(tf, 0);\n',
     '        exo_task_t target = (exo_task_t)arch_syscall_arg(tf, 0);\n'),
    ('ports/inbound/syscall.c', 'a refused yield reports success',
     '        arch_syscall_return(tf, (uint64_t)-1);\n        exo_trace(EXO_TRACE_SYSCALL_EXIT, caller, number, arch_syscall_result(tf));\n        return frame;',
     '        exo_trace(EXO_TRACE_SYSCALL_EXIT, caller, number, arch_syscall_result(tf));\n        return frame;'),
    ('ports/inbound/syscall.c', 'a refused yield gives the CPU up all the same',
     '        arch_syscall_return(tf, (uint64_t)-1);\n        exo_trace(EXO_TRACE_SYSCALL_EXIT, caller, number, arch_syscall_result(tf));\n        return frame;',
     '        arch_syscall_return(tf, (uint64_t)-1);\n        return sched_schedule(frame);'),
    ('ports/inbound/syscall.c', 'the yield resumes the giver, not the task it named',
     '        if (lent) return lent;\n',
     '        if (lent) return frame;\n'),
    ('ports/inbound/syscall.c', 'the yield is offered to the dispatchers like any call',
     '    if (number == SYS_YIELD_TO) {',
     '    if (number == SYS_YIELD_TO && 0) {'),
]
