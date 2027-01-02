#include "inbound/trap_policy.h"
#include "inbound/syscall.h"
#include "smp/kernel_lock.h"
#include "arch_init.h"
#include "console.h"
#include "cpu_local.h"
#include "frame.h"
#include "machine.h"
#include "newchip.h"
#include "sched/sched.h"
#include "smp.h"
#ifdef EXO_MAILBOX_TEST
#include "smp/mailbox.h"
#endif
#include "timer.h"

/* Which trap it was. What follows from it is shared code (ports/inbound/trap_policy.h). */
enum trap_kind {
    TRAP_SYSCALL,
    TRAP_TICK,
    TRAP_DEVICE,    /* a line of the interrupt controller */
    TRAP_OTHER_CPU, /* another CPU asked for this one */
    TRAP_FPU_OFF,   /* any exception a floating-point instruction raises with the registers off */
    TRAP_FAULT,     /* every other exception */
    TRAP_UNASKED,   /* an interrupt nothing enabled: the kernel's fault, whoever was running */
};

static bool from_task(const struct trapframe *tf) {
#error "blank: did tf interrupt user mode?"
    return true;
}

/* What the CPU recorded of the trap whose frame is `tf`. For the kinds that can end in a
 * report, `fault` is what it prints: the CPU's number and name for the exception, where it
 * was, and the address it was about if it was about one. */
static enum trap_kind read_trap(const struct trapframe *tf, struct exo_fault *fault) {
    *fault = (struct exo_fault){.pc = tf->pc};
#error "blank: fault's number, name, address, has_address and code, and the kind"
    return TRAP_FAULT;
}

/* Called by trap_entry.S with the frame it has just saved. Returns the frame to resume,
 * or 0 if this CPU has nothing to run. */
uint64_t newcpu_trap(struct trapframe *tf) {
    uint64_t frame = (uint64_t)(uintptr_t)tf;
    struct exo_fault fault;
    enum trap_kind kind = read_trap(tf, &fault);

    /* An exception in the kernel is fatal, and reported before the lock is asked for:
     * this CPU may be the one holding it. */
    bool exception = kind == TRAP_SYSCALL || kind == TRAP_FPU_OFF || kind == TRAP_FAULT;
    if (kind == TRAP_UNASKED || (exception && !from_task(tf))) exo_kernel_fault(&fault);

    /* A mailbox message is served without the kernel lock: it is what a CPU that holds the
     * lock can still be told. */
    if (kind == TRAP_OTHER_CPU) {
#error "blank: take the interrupt off before the reasons are read, so that one left after the read raises it again"
        uint32_t reasons = __atomic_exchange_n(&newcpu_this_cpu()->ipi_reasons, 0, __ATOMIC_ACQUIRE);
#ifdef EXO_MAILBOX_TEST
        if (reasons & (1U << EXO_IPI_MAILBOX)) core_mailbox_dispatch();
#endif
        if (!(reasons & (1U << EXO_IPI_RESCHEDULE))) return frame | FRAME_NO_LOCK;
        exo_kernel_enter();
        return sched_reschedule(frame);
    }

    exo_kernel_enter();
    switch (kind) {
    case TRAP_TICK:
        newcpu_tick_taken();
        return exo_timer_tick(frame);
    case TRAP_DEVICE: {
        /* The boot disk is served here, and its line may interrupt again. Any other line's
         * driver is a task, which is told: the line stays held back until the task has
         * served the device (SYS_IRQ_DONE). */
        uint32_t line = newchip_claim();
        if (machine_disk_interrupt(line)) machine_line_served(line);
        else if (line) exo_irq_notify(line);
        return sched_resume_after_irq(frame);
    }
    case TRAP_SYSCALL:
#error "blank: where the CPU leaves tf->pc at the instruction that called, move it behind it"
#ifdef EXO_KERNEL_FAULT_TEST
        /* Fault in the kernel with the kernel lock held. */
        *(volatile uintptr_t *)(uintptr_t)EXO_KERNEL_FAULT_TEST_ADDR = 1;
#endif
        return exo_syscall_enter(tf);
    case TRAP_FPU_OFF:
        return exo_fpu_first_use(tf, &fault);
    default:
        return exo_user_fault(tf, &fault);
    }
}

/* Called by trap_entry.S once it has moved to the stack of what runs next. */
void newcpu_trap_complete(void) {
    exo_kernel_leave();
}

void arch_traps_init(uint64_t kstack_top) {
    newcpu_this_cpu()->kernel_sp = kstack_top;
    newcpu_cpu_setup();
    if (!newchip_init())
        kprint("[IRQ] No interrupt controller this kernel can use: no device will interrupt.\n");
}
