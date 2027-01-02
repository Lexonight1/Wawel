"""Broken versions of what the timer tick does about time slices: counting the tick
before anything is rescheduled, and looking for a stranded task when the tick is paused.

Run it: python3 tests/broken_versions.py tests/broken_versions/trap_policy.py"""
TARGET = "test-trap-policy"
BROKEN = [
    ('ports/inbound/trap_policy.c', 'the tick is not counted',
     '    sched_tick_begin();\n    block_irq_tick();',
     '    block_irq_tick();'),
    ('ports/inbound/trap_policy.c', "the tick is counted after this CPU's turn has been ended by it",
     '    sched_tick_begin();\n    block_irq_tick();\n\n    uint32_t cpu_count = arch_cpu_count();\n    if (cpu_count > EXO_MAX_CPUS) cpu_count = EXO_MAX_CPUS;\n    uint32_t this_cpu = arch_cpu_id();\n    for (uint32_t cpu = 0; cpu < cpu_count; cpu++) {\n        if (cpu != this_cpu && sched_tick_needed(cpu)) arch_send_ipi(cpu, EXO_IPI_RESCHEDULE);\n    }\n\n    uint64_t next = sched_schedule(frame);\n',
     '    block_irq_tick();\n\n    uint32_t cpu_count = arch_cpu_count();\n    if (cpu_count > EXO_MAX_CPUS) cpu_count = EXO_MAX_CPUS;\n    uint32_t this_cpu = arch_cpu_id();\n    for (uint32_t cpu = 0; cpu < cpu_count; cpu++) {\n        if (cpu != this_cpu && sched_tick_needed(cpu)) arch_send_ipi(cpu, EXO_IPI_RESCHEDULE);\n    }\n\n    uint64_t next = sched_schedule(frame);\n    sched_tick_begin();\n'),
    ('ports/inbound/trap_policy.c', 'a stranded task is never looked for',
     '        sched_report_stranded();\n',
     ''),
    ('ports/inbound/trap_policy.c', 'a stranded task is looked for at every tick',
     '    if (!sched_any_tick_needed() && !block_irq_busy()) {',
     '    sched_report_stranded();\n    if (!sched_any_tick_needed() && !block_irq_busy()) {'),
    ('ports/inbound/trap_policy.c', 'a first use of the floating-point registers ends the task',
     'return sched_fpu_start(tf) ? (uint64_t)(uintptr_t)tf : exo_user_fault(tf, fault);',
     'sched_fpu_start(tf); return exo_user_fault(tf, fault);'),
    ('ports/inbound/trap_policy.c', 'an instruction the CPU refuses is tried again for ever',
     'return sched_fpu_start(tf) ? (uint64_t)(uintptr_t)tf : exo_user_fault(tf, fault);',
     '(void)fault; sched_fpu_start(tf); return (uint64_t)(uintptr_t)tf;'),
]
