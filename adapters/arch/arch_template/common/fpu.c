#include "fpu.h"
#include "frame.h"
#include "machine.h"
#include "sched/sched.h"

/* The floating-point registers as they are kept, and their control and status register.
 * Registers wider than these (vectors) stay off for everybody until they are kept too. */
struct fpu_registers {
#error "blank: each register, whole, and the control and status"
    uint64_t f[32];
    uint64_t control;
};
static struct fpu_registers kept[MAX_TASKS];
/* What a program starts with. Every byte zero, which must mean: round to nearest, no flag
 * set, no exception taken. */
#error "blank: is that so here? Otherwise give it its value"
static const struct fpu_registers new_program;

static void store(struct fpu_registers *to) {
#error "blank"
}

static void fill(const struct fpu_registers *from) {
#error "blank"
}

/* The switch: off, a task's floating-point instruction is a trap. */
static void registers_on(bool on) {
#error "blank"
}

bool arch_fpu_start(struct trapframe *tf) {
    if (!newcpu_has_fpu) return false;
    registers_on(true);
    fill(&new_program);
#error "blank: where the switch is in a task's saved status, in tf as well"
    return true;
}

void arch_fpu_save(uint32_t slot) {
    store(&kept[slot]);
    fill(&new_program);
    registers_on(false);
}

void arch_fpu_load(uint32_t slot) {
    registers_on(true);
    fill(&kept[slot]);
}
