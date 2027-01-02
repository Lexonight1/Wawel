#include "fpu.h"
#include "csr.h"
#include "frame.h"
#include "machine.h"
#include "sched/sched.h"

/* f0 to f31 as the D extension has them, of 64 bits on a 32-bit CPU too, then the control and status register. */
struct fpu_registers {
    uint64_t f[32];
    uint64_t fcsr;
};

static struct fpu_registers kept[MAX_TASKS];
static const struct fpu_registers new_program; /* every register zero: round to nearest, no flag */

#define EVERY_REGISTER \
    ".irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"

static void store(struct fpu_registers *to) {
    unsigned long fcsr;
    __asm__ volatile (".option push\n .option arch, +d\n"
                      EVERY_REGISTER "fsd f\\n, 8 * \\n(%1)\n .endr\n"
                      "frcsr %0\n .option pop"
                      : "=&r"(fcsr) : "r"(to) : "memory");
    to->fcsr = fcsr;
}

static void fill(const struct fpu_registers *from) {
    __asm__ volatile (".option push\n .option arch, +d\n"
                      EVERY_REGISTER "fld f\\n, 8 * \\n(%0)\n .endr\n"
                      "fscsr %1\n .option pop"
                      : : "r"(from), "r"((unsigned long)from->fcsr) : "memory");
}

/* The switch is sstatus.FS. A task's own is in its saved frame, which the return to the
 * task loads: once set there it stays. This CPU's is what the kernel itself runs with. */
bool arch_fpu_start(struct trapframe *tf) {
    if (!riscv_has_fpu) return false;
    csr_set(sstatus, SSTATUS_FS);
    fill(&new_program);
    tf->sstatus |= SSTATUS_FS;
    return true;
}

void arch_fpu_save(uint32_t slot) {
    store(&kept[slot]);
    fill(&new_program);
    csr_clear(sstatus, SSTATUS_FS);
}

void arch_fpu_load(uint32_t slot) {
    csr_set(sstatus, SSTATUS_FS);
    fill(&kept[slot]);
}
