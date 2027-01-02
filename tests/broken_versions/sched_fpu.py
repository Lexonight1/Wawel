"""Broken versions of when a task has the floating-point registers, and of their switch
from one task to another.

Run it: python3 tests/broken_versions.py tests/broken_versions/sched_fpu.py"""
TARGET = "test-sched-fpu"
F = 'core/sched/sched.c'
SAVE = '    if (task->uses_fpu) arch_fpu_save((uint32_t)(task - tasks));\n'
LOAD = '    if (t->uses_fpu && t->running_cpu != cpu_idx) arch_fpu_load((uint32_t)slot);\n'
START = 'if (task->state != TASK_RUNNABLE || task->uses_fpu || !arch_fpu_start(tf)) return false;'
BROKEN = [
    (F, "a task leaves its registers behind", SAVE, ''),
    (F, "every task's registers are saved, whether it has them or not",
     SAVE, '    arch_fpu_save((uint32_t)(task - tasks));\n'),
    (F, "only a task that can still run has its registers saved",
     SAVE, '    if (task->uses_fpu && task->state == TASK_RUNNABLE) arch_fpu_save((uint32_t)(task - tasks));\n'),
    (F, "an ended task leaves its registers behind",
     SAVE, '    if (task->uses_fpu && task->state != TASK_ZOMBIE) arch_fpu_save((uint32_t)(task - tasks));\n'),
    (F, "every task's registers are kept in one place",
     SAVE, '    if (task->uses_fpu) arch_fpu_save(0);\n'),
    (F, "a task does not get its registers back", LOAD, ''),
    (F, "every task is given registers when it is put on a CPU",
     LOAD, '    if (t->running_cpu != cpu_idx) arch_fpu_load((uint32_t)slot);\n'),
    (F, "a task that stays has its registers loaded over its own",
     LOAD, '    if (t->uses_fpu) arch_fpu_load((uint32_t)slot);\n'),
    (F, "whether it left is asked after it is this CPU's again",
     LOAD + '    t->running_cpu = cpu_idx;\n', '    t->running_cpu = cpu_idx;\n' + LOAD),
    (F, "a first use is not noted", '    task->uses_fpu = true;\n', ''),
    (F, "a second trap is taken for a first use",
     START, 'if (task->state != TASK_RUNNABLE || !arch_fpu_start(tf)) return false;'),
    (F, "a task that has been ended is given the registers",
     START, 'if (task->uses_fpu || !arch_fpu_start(tf)) return false;'),
    (F, "a CPU without the registers is taken to have given them",
     START, 'if (task->state != TASK_RUNNABLE || task->uses_fpu) return false;\n    arch_fpu_start(tf);'),
    (F, "a CPU that runs no task gives them to somebody",
     'if (cpu_idx >= EXO_MAX_CPUS || current_idx[cpu_idx] < 0) return false;\n    struct task *task = &tasks[current_idx[cpu_idx]];\n    if (task->state',
     'if (cpu_idx >= EXO_MAX_CPUS) return false;\n    struct task *task = &tasks[current_idx[cpu_idx] < 0 ? 0 : current_idx[cpu_idx]];\n    if (task->state'),
]
