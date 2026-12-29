#include "virtio_task_queue.h"
#include "inbound/syscall_internal.h"
#include "syscall_frame.h"
#include "mmu.h"

/* The calls a task makes on a virtio device it drives (SYS_QUEUE_BEGIN to SYS_QUEUE_END),
 * for a machine that has such devices: its own dispatcher offers them here. Each needs
 * the capability for the device's queue, with the right to write. What the task passes
 * by address is copied in once, checked as a copy and used as that copy. */
static int64_t queue_call(exo_task_t caller, uint64_t number, struct trapframe *tf) {
    const struct exo_cap *cap = exo_cap_lookup(caller, (cap_id_t)arch_syscall_arg(tf, 0), CAP_RIGHT_WRITE);
    if (!cap || cap->type != CAP_DEVICE_QUEUE) return EXO_QUEUE_EINVAL;
    uint64_t transport = cap->resource, space = mmu_current_space();
    uint64_t arg1 = arch_syscall_arg(tf, 1), arg2 = arch_syscall_arg(tf, 2), arg3 = arch_syscall_arg(tf, 3);

    switch (number) {
    case SYS_QUEUE_BEGIN:
        if (arg1 > UINT32_MAX || arg2 > UINT32_MAX) return EXO_QUEUE_EINVAL;
        return virtio_task_queue_begin(caller, transport, (uint32_t)arg1, (uint32_t)arg2);
    case SYS_QUEUE_CONFIG:
        if (arg1 > UINT32_MAX || arg2 > 1 || arg3 > UINT8_MAX) return EXO_QUEUE_EINVAL;
        return virtio_task_queue_config(caller, transport, (uint32_t)arg1, arg2 != 0, (uint8_t)arg3);
    case SYS_QUEUE_GO:
        return virtio_task_queue_go(caller, transport);
    case SYS_QUEUE_SUBMIT: {
        struct exo_queue_request request;
        uint8_t copied[EXO_QUEUE_COPY_MAX];
        if (!exo_validate_user_buffer(space, arg1, sizeof(request), false)) return EXO_QUEUE_EINVAL;
        exo_copy_from_user(&request, arg1, sizeof(request));
        bool has_copy = request.buffer_count && (request.buffers[0].flags & EXO_QUEUE_COPIED);
        if (has_copy) {
            /* The length is the copy's: it is looked at before anything is copied by it. */
            uint32_t length = request.buffers[0].length;
            if (!length || length > sizeof(copied) ||
                !exo_validate_user_buffer(space, request.buffers[0].vaddr, length, false)) return EXO_QUEUE_EINVAL;
            exo_copy_from_user(copied, request.buffers[0].vaddr, length);
        }
        return virtio_task_queue_submit(caller, space, transport, &request, has_copy ? copied : 0);
    }
    case SYS_QUEUE_TAKE: {
        struct exo_queue_done done;
        if (!exo_validate_user_buffer(space, arg1, sizeof(done), true)) return EXO_QUEUE_EINVAL;
        int taken = virtio_task_queue_take(caller, transport, &done);
        if (taken == 1) exo_copy_to_user(arg1, &done, sizeof(done));
        return taken;
    }
    default: /* SYS_QUEUE_END */
        return virtio_task_queue_end(caller, transport);
    }
}

bool virtio_task_queue_syscall(exo_task_t caller, uint64_t number, struct trapframe *tf) {
    if (number < SYS_QUEUE_BEGIN || number > SYS_QUEUE_END) return false;
    arch_syscall_return(tf, (uint64_t)queue_call(caller, number, tf));
    return true;
}
