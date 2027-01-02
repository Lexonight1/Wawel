#include "fpu.h"
#include "sched/sched.h"
#include "sysreg.h"

/* The floating-point and Advanced SIMD registers q0 to q31, then the two that say how to
 * compute and what has happened. */
struct fpu_registers {
    uint64_t q[32][2];
    uint64_t fpcr, fpsr;
} __attribute__((aligned(16)));

static struct fpu_registers kept[MAX_TASKS];
static const struct fpu_registers new_program; /* every register zero: round to nearest, no flag */

/* `op` (stp or ldp) on all 32, a pair at a time. */
#define EVERY_PAIR(op) \
    ".irp n, 0,2,4,6,8,10,12,14,16,18,20,22,24,26,28,30\n" \
    ".set next, \\n + 1\n .irp m, 1,3,5,7,9,11,13,15,17,19,21,23,25,27,29,31\n" \
    ".if \\m == next\n " op " q\\n, q\\m, [%0, #16 * \\n]\n .endif\n .endr\n .endr\n"

static void store(struct fpu_registers *to) {
    __asm__ volatile (".arch_extension simd\n" EVERY_PAIR("stp") ".arch_extension nosimd"
                      : : "r"(to) : "memory");
    to->fpcr = sysreg_read(FPCR);
    to->fpsr = sysreg_read(FPSR);
}

static void fill(const struct fpu_registers *from) {
    __asm__ volatile (".arch_extension simd\n" EVERY_PAIR("ldp") ".arch_extension nosimd"
                      : : "r"(from) : "memory");
    sysreg_write(FPCR, from->fpcr);
    sysreg_write(FPSR, from->fpsr);
}

static void turn_on(void) {
    sysreg_write(CPACR_EL1, CPACR_FPU_ON);
    sysreg_sync();
}

bool arch_fpu_start(struct trapframe *tf) {
    (void)tf;
    if (PFR0_FP(sysreg_read(ID_AA64PFR0_EL1)) == PFR0_NO_FP) return false;
    turn_on();
    fill(&new_program);
    return true;
}

void arch_fpu_save(uint32_t slot) {
    store(&kept[slot]);
    fill(&new_program);
    sysreg_write(CPACR_EL1, CPACR_ALL_OFF);
    sysreg_sync();
}

void arch_fpu_load(uint32_t slot) {
    turn_on();
    fill(&kept[slot]);
}
