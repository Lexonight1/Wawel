#include "inbound/trap_policy.h"
#include "inbound/syscall.h"
#include "smp/kernel_lock.h"
#include "arch_init.h"
#include "console.h"
#include "cpu_local.h"
#include "frame.h"
#include "gic.h"
#include "machine.h"
#include "sched/sched.h"
#include "smp.h"
#ifdef EXO_MAILBOX_TEST
#include "smp/mailbox.h"
#endif
#include "sysreg.h"
#include "timer.h"

/* The four kinds of exception a vector entry is for; each comes from four places
 * (trap_entry.S), which makes the sixteen entries. From entry 8 on the place is a task. */
enum { KIND_SYNCHRONOUS, KIND_IRQ, KIND_FIQ, KIND_SERROR, KINDS };
#define FROM_TASK 8U

/* The class of a synchronous exception (ESR_EL1, bits 31 to 26; the Arm Architecture
 * Reference Manual's table of exception classes). The ones not named are not taken to
 * EL1 from a kernel or a program of this system, or are reserved. */
#define CLASS_FPU 0x07U /* the floating-point registers are off (CPACR_EL1) */
#define CLASS_SVC 0x15U
static const char *const class_names[64] = {
    [0x00] = "Unknown reason",
    [CLASS_FPU] = "Floating-point or vector instruction",
    [0x0E] = "Illegal execution state",
    [0x15] = "Supervisor call",
    [0x18] = "System register access",
    [0x20] = "Instruction abort from user mode",
    [0x21] = "Instruction abort in the kernel",
    [0x22] = "Program counter misaligned",
    [0x24] = "Data abort from user mode",
    [0x25] = "Data abort in the kernel",
    [0x26] = "Stack pointer misaligned",
    [0x3C] = "Breakpoint instruction",
};

static const char *const other_names[KINDS] = {
    [KIND_IRQ]    = "Interrupt with no handler",
    [KIND_FIQ]    = "Fast interrupt with no handler",
    [KIND_SERROR] = "System error",
};

/* An address the kernel maps nothing at, which the EXO_KERNEL_FAULT_TEST build writes to. */
#define EXO_KERNEL_FAULT_TEST_ADDR 0xFFFFFFBF00000000ULL

/* What the CPU recorded about the exception it took through entry `vector`, at `pc`.
 * FAR_EL1 is the address for the aborts and the misaligned program counter; for the
 * others it says nothing. */
static struct exo_fault describe_fault(unsigned vector, uint64_t pc) {
    uint64_t syndrome = sysreg_read(ESR_EL1);
    unsigned kind = vector % KINDS, class = ESR_CLASS(syndrome);
    bool synchronous = kind == KIND_SYNCHRONOUS;
    return (struct exo_fault){
        .number = synchronous ? class : vector,
        .name = synchronous ? class_names[class] : other_names[kind],
        .code = syndrome,
        .pc = pc,
        .address = sysreg_read(FAR_EL1),
        .has_address = synchronous && (class == 0x20 || class == 0x21 || class == 0x22 ||
                                       class == 0x24 || class == 0x25),
    };
}

/* Called by trap_entry.S for an entry nothing should arrive at: a fault in the kernel. */
__attribute__((noreturn)) void arm64_kernel_trap(uint64_t vector) {
    struct exo_fault fault = describe_fault((unsigned)vector, sysreg_read(ELR_EL1));
    exo_kernel_fault(&fault); /* without the kernel lock: this CPU may be holding it */
}

/* Called by trap_entry.S with the entry taken and the frame it has just saved: a
 * synchronous exception from a task, or an interrupt. Returns the frame to resume, or 0
 * if this CPU has nothing to run. */
uint64_t arm64_trap(uint64_t vector, struct trapframe *tf) {
    uint64_t frame = (uint64_t)(uintptr_t)tf;

    /* The entry built this frame where the CPU's own stack pointer stood, which for a
     * task must be the top of its kernel stack (trap_entry.S). Anywhere else, the kernel
     * has lost track of its stacks: stop before anything is written through them. */
    if (vector >= FROM_TASK && frame + sizeof(*tf) != arm64_this_cpu()->kernel_sp) {
        struct exo_fault fault = {.number = vector, .pc = tf->pc, .address = frame, .has_address = true,
                                  .name = "Trap frame not at the top of the task's kernel stack"};
        exo_kernel_fault(&fault);
    }

    if (vector % KINDS == KIND_SYNCHRONOUS) {
        exo_kernel_enter();
        /* The saved program counter is already past the instruction that made the call. */
        if (ESR_CLASS(sysreg_read(ESR_EL1)) == CLASS_SVC) {
#ifdef EXO_KERNEL_FAULT_TEST
            /* Fault in the kernel with the kernel lock held: tests/arm64_boot_qemu.py. */
            *(volatile uint64_t *)EXO_KERNEL_FAULT_TEST_ADDR = 1;
#endif
            return exo_syscall_enter(tf);
        }
        struct exo_fault fault = describe_fault((unsigned)vector, tf->pc);
        return fault.number == CLASS_FPU ? exo_fpu_first_use(tf, &fault) : exo_user_fault(tf, &fault);
    }

    /* Another CPU asked for this one. A mailbox message is served without the kernel
     * lock, as on every machine: it is what a CPU that holds the lock can still be told. */
    uint32_t taken = arm_gic_take(), call;
    if (arm_gic_called(taken, &call)) {
        arm_gic_served(taken);
#ifdef EXO_MAILBOX_TEST
        if (call == EXO_IPI_MAILBOX) core_mailbox_dispatch();
#endif
        if (call != EXO_IPI_RESCHEDULE) return frame | FRAME_NO_LOCK;
        exo_kernel_enter();
        return sched_reschedule(frame);
    }

    exo_kernel_enter();
    uint32_t line = arm_gic_line(taken);
    if (arm_tick_taken(line)) {
        arm_gic_served(taken);
        return exo_timer_tick(frame);
    }
    /* The boot disk is served here, as the PC's is, and its line may interrupt again.
     * Any other line's driver is a task, which is told: that line is held back until
     * the task has served the device (SYS_IRQ_DONE). Left enabled, a line that stays
     * raised would only interrupt again at once. */
    if (line && !machine_disk_interrupt(line)) {
        arm_gic_disable(line);
        exo_irq_notify(line);
    }
    arm_gic_served(taken);
    return sched_resume_after_irq(frame);
}

/* Called by trap_entry.S once it has moved to the stack of what runs next. */
void arm64_trap_complete(void) {
    exo_kernel_leave();
}

void arch_traps_init(uint64_t kstack_top) {
    /* VBAR_EL1 has pointed at the vectors since the entry stub. Until the scheduler
     * names a task's stack, a trap from user mode has this one. */
    arm64_this_cpu()->kernel_sp = kstack_top;
    arm_cpu_setup();
    if (!arm_gic_init())
        kprint("[IRQ] No interrupt controller this kernel can use: no device will interrupt.\n");
    arm64_this_cpu()->gic_mask = arm_gic_cpu_init();
}
