#include "idt.h"
#include "mmu.h"
#include "inbound/syscall_internal.h"

/* The block in a task's memory that holds a syscall's arguments and takes its further
 * results (syscall_frame_arch.h has the convention). It is copied as everything of a
 * task's is: the address is checked against the task's own mappings, and the copy goes
 * through the user-access window.
 *
 * A block the task may not read and write is the task's fault, as it would be if the
 * INT instruction read it: the call is not made, the task ends and the console says so.
 * It must be writable already then: after the call the work is done, and there would be
 * nowhere to say what came of it. */
#define BLOCK_BYTES sizeof(((struct trapframe *)0)->values)

static bool block_is_the_tasks(const struct trapframe *tf) {
    return exo_validate_user_buffer(mmu_current_space(), tf->ecx, BLOCK_BYTES, true);
}

static struct exo_fault block_fault(const struct trapframe *tf) {
    return (struct exo_fault){
        .number = tf->vector,
        .name = "Syscall Arguments",
        .pc = tf->eip,
        .address = tf->ecx,
        .has_address = true,
    };
}

bool trap_syscall_arguments(struct trapframe *tf, struct exo_fault *fault) {
    for (unsigned i = 0; i < 8; i++) tf->values[i] = 0;
    if (!tf->ecx) return true;
    if (!block_is_the_tasks(tf)) {
        *fault = block_fault(tf);
        return false;
    }
    exo_copy_from_user(tf->values, tf->ecx, BLOCK_BYTES);
    return true;
}

/* `frame` is what this CPU resumes next, in its own address space by now. Whoever set its
 * further results, and however long ago, they are left in the task's memory here. A task
 * whose block is gone by then, or which named none, ends, and another may come in its
 * place. */
uint64_t trap_syscall_results(uint64_t frame) {
    while (frame) {
        struct trapframe *tf = (struct trapframe *)(uintptr_t)frame;
        uint32_t results = tf->results;
        if (!results) break;
        tf->results = 0;
        if (block_is_the_tasks(tf)) {
            for (unsigned i = 1; i < 4; i++)
                if (results & 1U << i)
                    exo_copy_to_user(tf->ecx + i * sizeof(uint64_t), &tf->values[2 * i], sizeof(uint64_t));
            break;
        }
        struct exo_fault fault = block_fault(tf);
        frame = exo_user_fault(tf, &fault);
    }
    return frame;
}
