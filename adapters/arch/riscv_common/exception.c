#include "inbound/trap_policy.h"
#include "inbound/syscall.h"
#include "smp/kernel_lock.h"
#include "arch_init.h"
#include "cpu_local.h"
#include "csr.h"
#include "console.h"
#include "frame.h"
#include "machine.h"
#include "plic.h"
#include "sched/sched.h"
#include "smp.h"
#ifdef EXO_MAILBOX_TEST
#include "smp/mailbox.h"
#endif
#include "timer.h"

/* scause for an exception (the Privileged Architecture, table of supervisor cause
 * codes). The ones not named are reserved. */
static const char *const exception_names[16] = {
    [0]  = "Instruction address misaligned",
    [1]  = "Instruction access fault",
    [2]  = "Illegal instruction",
    [3]  = "Breakpoint",
    [4]  = "Load address misaligned",
    [5]  = "Load access fault",
    [6]  = "Store address misaligned",
    [7]  = "Store access fault",
    [8]  = "Environment call from user mode",
    [9]  = "Environment call from supervisor mode",
    [12] = "Instruction page fault",
    [13] = "Load page fault",
    [15] = "Store page fault",
};

/* An address the kernel maps nothing at, which the EXO_KERNEL_FAULT_TEST build writes to. */
#define EXO_KERNEL_FAULT_TEST_ADDR 0x0000003F00000000ULL

/* What the CPU recorded about the trap whose frame is `tf`. stval is the address for the
 * misaligned, access and page faults; for the others it says nothing about memory. */
static struct exo_fault describe_fault(uint64_t cause, const struct trapframe *tf) {
    bool interrupt = cause & SCAUSE_INTERRUPT;
    return (struct exo_fault){
        .number = cause,
        .name = interrupt ? "Interrupt with no handler"
                          : (cause < 16 ? exception_names[cause] : 0),
        .pc = tf->sepc,
        .address = csr_read(stval),
        .has_address = !interrupt && cause != SCAUSE_ILLEGAL && cause != SCAUSE_BREAKPOINT &&
                       cause != SCAUSE_USER_ECALL && cause != SCAUSE_SUPERVISOR_ECALL,
    };
}

/* Called by trap_entry.S with the frame it has just saved. Returns the frame to resume,
 * or 0 if this CPU has nothing to run. */
uint64_t riscv_trap(struct trapframe *tf) {
    uint64_t cause = csr_read(scause), frame = (uint64_t)(uintptr_t)tf;
    bool from_task = !(tf->sstatus & SSTATUS_SPP);

    /* An exception in the kernel is fatal, and reported before the lock is asked for:
     * this CPU may be the one holding it. */
    if (!(cause & SCAUSE_INTERRUPT) && !from_task) {
        struct exo_fault fault = describe_fault(cause, tf);
        exo_kernel_fault(&fault);
    }

    /* Another CPU asked for this one. The interrupt is taken off before the reasons are
     * read, so a reason set after the read raises it again. A mailbox message is served
     * without the kernel lock, as on every machine: it is what a CPU that holds the lock
     * can still be told. */
    if (cause == (SCAUSE_INTERRUPT | SCAUSE_SOFTWARE)) {
        csr_clear(sip, SIE_SOFTWARE);
        uint32_t reasons = __atomic_exchange_n(&riscv_this_cpu()->ipi_reasons, 0, __ATOMIC_ACQUIRE);
#ifdef EXO_MAILBOX_TEST
        if (reasons & (1U << EXO_IPI_MAILBOX)) core_mailbox_dispatch();
#endif
        if (!(reasons & (1U << EXO_IPI_RESCHEDULE))) return frame | FRAME_NO_LOCK;
        exo_kernel_enter();
        return sched_reschedule(frame);
    }

    exo_kernel_enter();
    if (cause == (SCAUSE_INTERRUPT | SCAUSE_TIMER)) {
        riscv_tick_taken();
        return exo_timer_tick(frame);
    }
    if (cause == (SCAUSE_INTERRUPT | SCAUSE_EXTERNAL)) {
        /* The boot disk is served here, as the PC's is, and its line may interrupt again.
         * Any other line's driver is a task, which is told: that line stays claimed, and
         * so held back, until the task has served the device (SYS_IRQ_DONE). Completing
         * it here would only have the device interrupt again at once. */
        uint32_t line = riscv_plic_claim();
        if (machine_disk_interrupt(line)) machine_line_served(line);
        else if (line) exo_irq_notify(line);
        return sched_resume_after_irq(frame);
    }
    if (cause == SCAUSE_USER_ECALL) {
        tf->sepc += 4; /* the task resumes after its ecall instruction */
#ifdef EXO_KERNEL_FAULT_TEST
        /* Fault in the kernel with the kernel lock held: tests/riscv_boot_qemu.py. */
        *(volatile uint64_t *)EXO_KERNEL_FAULT_TEST_ADDR = 1;
#endif
        return exo_syscall_enter(tf);
    }
    struct exo_fault fault = describe_fault(cause, tf);
    if (cause & SCAUSE_INTERRUPT) exo_kernel_fault(&fault); /* an interrupt nothing enabled */
    /* With the registers off, a floating-point instruction is an illegal one. */
    return cause == SCAUSE_ILLEGAL ? exo_fpu_first_use(tf, &fault) : exo_user_fault(tf, &fault);
}

/* Called by trap_entry.S once it has moved to the stack of what runs next. */
void riscv_trap_complete(void) {
    exo_kernel_leave();
}

void arch_traps_init(uint64_t kstack_top) {
    /* stvec has pointed at the trap entry since the first instruction (boot_entry.S). */
    riscv_this_cpu()->kernel_sp = kstack_top;
    riscv_cpu_setup();
    if (!riscv_plic_init())
        kprint("[IRQ] No interrupt controller this kernel can use: no device will interrupt.\n");
}
