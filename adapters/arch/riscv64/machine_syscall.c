#include "machine_syscall.h"
#include "inbound/syscall.h"
#include "plic.h"
#include "virtio/virtio_task_queue.h"

/* This machine's syscalls of its own: those for a virtio device that a task drives
 * through the kernel, and one more, because an interrupt line here stays raised until
 * the device is served. */
bool arch_dispatch_machine_syscall(exo_task_t caller, uint64_t number, struct trapframe *tf) {
    if (virtio_task_queue_syscall(caller, number, tf)) return true;
    if (number != SYS_IRQ_DONE) return false;
    /* The holder of a line has served its device: the line may interrupt again. */
    const struct exo_cap *cap = exo_cap_lookup(caller, (cap_id_t)arch_syscall_arg(tf, 0),
                                               CAP_RIGHT_READ);
    bool allowed = cap && cap->type == CAP_IRQ;
    if (allowed) riscv_plic_complete((uint32_t)cap->resource);
    arch_syscall_return(tf, allowed ? 0 : (uint64_t)-1);
    return true;
}
