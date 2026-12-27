#include "machine_syscall.h"
#include "inbound/syscall.h"
#include "plic.h"

/* This machine's one syscall of its own. Its devices are reached through capabilities
 * the portable syscalls serve (a device's registers are a page a driver maps); what they
 * do not cover is that an interrupt line here stays raised until the device is served. */
bool arch_dispatch_machine_syscall(exo_task_t caller, uint64_t number, struct trapframe *tf) {
    if (number != SYS_IRQ_DONE) return false;
    /* The holder of a line has served its device: the line may interrupt again. */
    const struct exo_cap *cap = exo_cap_lookup(caller, (cap_id_t)arch_syscall_arg(tf, 0),
                                               CAP_RIGHT_READ);
    bool allowed = cap && cap->type == CAP_IRQ;
    if (allowed) riscv_plic_complete((uint32_t)cap->resource);
    arch_syscall_return(tf, allowed ? 0 : (uint64_t)-1);
    return true;
}
