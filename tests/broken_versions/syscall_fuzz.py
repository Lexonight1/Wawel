"""Kernels with one protection taken out, for the syscall fuzzer to find.

A fuzz run that reports nothing proves nothing by itself: each of these must end the run
within the minute a run is given. One that does not is a hole in the fuzz target (what
it tries, or what it checks), closed before its silence is believed.

Run it: python3 tests/broken_versions.py tests/broken_versions/syscall_fuzz.py"""
TARGET = "fuzz-syscall"
MEM = 'ports/inbound/syscall_mem.c'
IO = 'ports/inbound/syscall_io.c'
IPC = 'ports/inbound/syscall_ipc.c'
CAP = 'core/cap/cap.c'
SCHED = 'core/sched/sched.c'
BROKEN = [
    (MEM, 'a user buffer is taken without asking whether it is mapped',
     '        if (!mmu_check_user_page(space, page, require_write)) {\n            return false;\n        }\n',
     '        (void)space; (void)require_write;\n'),
    (MEM, 'a buffer the kernel writes is taken though the task may only read it',
     '        if (!mmu_check_user_page(space, page, require_write)) {',
     '        if (!mmu_check_user_page(space, page, false)) {'),
    (IO, 'a task that is not root makes itself root',
     '        if (!sched_get_identity(caller, &uid, &gid) || uid != 0 ||',
     '        if (!sched_get_identity(caller, &uid, &gid) ||'),
    (IO, 'the list of tasks is written past what was asked for',
     '        for (int slot = 0; written < max_cnt &&\n                           sched_next_task_info',
     '        for (int slot = 0; sched_next_task_info'),
    (CAP, "a revoked capability's room is not given back",
     '    credit(payer(cap));\n\n    if (cap->bound_space != 0) {', '    if (cap->bound_space != 0) {'),
    (CAP, 'a frame goes back while a task still has it mapped',
     '        mmu_unmap_page(cap->bound_space, cap->bound_vaddr);\n        cap->bound_space  = 0;',
     '        cap->bound_space  = 0;'),
    (CAP, 'the right to inspect tasks can be copied',
     'src->type != CAP_NOTIFICATION && src->type != CAP_DOORBELL)) {',
     'src->type != CAP_NOTIFICATION && src->type != CAP_DOORBELL && src->type != CAP_INSPECT)) {'),
    (IPC, 'a sender fills a mailbox it is no spawner of',
     "    if (caller != 0 && sched_task_at_slot(dest_slot)->parent != caller &&\n        (has_one || unasked >= MAILBOX_SLOTS - 1)) return false;\n",
     '    (void)has_one; (void)unasked;\n'),
    (SCHED, "a task's capabilities outlive it",
     '    size_t reclaimed = exo_cap_revoke_by_owner(t->id);', '    size_t reclaimed = 0;'),
    (IO, 'a task writes the disk below the filesystem',
     '            !block_write_allowed(arch_syscall_arg(tf, 1), arch_syscall_arg(tf, 2)) ||\n',
     '            arch_syscall_arg(tf, 1) >= EXOFS_DATA_END_LBA ||\n'),
    ('ports/outbound/block.h', "a task writes the disk between the filesystem's two areas",
     'block_range_within(lba, count, EXOFS_BASE_LBA, EXOFS_END_LBA) ||\n           block_range_within(lba, count, EXOFS_DATA_LBA, EXOFS_DATA_END_LBA);',
     'block_range_within(lba, count, EXOFS_BASE_LBA, EXOFS_DATA_END_LBA);'),
    (IO, 'a request the disk has answered keeps its memory pinned',
     '    struct io_wait *io = opaque;\n    if (!io_release_pins(io)) return;\n', '    struct io_wait *io = opaque;\n'),
    ('core/block/block.c', 'the disk is asked for sectors beyond its end',
     '    return !active_ops->total_sectors ||\n           (lba < active_ops->total_sectors && count <= active_ops->total_sectors - lba);',
     '    return true;'),
    (SCHED, "a task's memory is cleared away while the disk still has a request of its",
     '    if (t->resources_cleaned || t->io_in_flight) return 0;', '    if (t->resources_cleaned) return 0;'),
    (SCHED, 'a time slice is given out twice',
     '        if (slice_cap[i] != EXO_INVALID_CAP) continue;\n', ''),
    (SCHED, 'a task that runs is changed by who made it',
     '    return slot >= 0 && tasks[slot].state == TASK_LOADING ? slot : -1;', '    return slot;'),
    (SCHED, 'a task is changed by one that did not make it',
     '    int slot = sched_is_child(spawner, id) ? sched_get_task_slot(id) : -1;',
     '    (void)spawner;\n    int slot = sched_get_task_slot(id);'),
    (IO, 'an ordinary user makes a task for root',
     '    } else if (own_uid != 0) return 0;\n', '    }\n'),
    (CAP, 'a page is put into a task while its giver has it mapped',
     '    if (!held || held->type != CAP_FRAME || held->bound_space != 0 || !charge(child)) return false;',
     '    if (!held || held->type != CAP_FRAME || !charge(child)) return false;'),
]
