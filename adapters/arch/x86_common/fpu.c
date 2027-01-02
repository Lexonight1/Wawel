#include "fpu.h"
#include "fpu_switch.h"
#include "size_arch.h"
#include "sched/sched.h"

/* The x87, MMX and SSE registers, in the 512 bytes FXSAVE lays them out in (Intel SDM,
 * volume 1, "FXSAVE Area"). Every CPU this kernel boots on has them. AVX's are not here: the kernel
 * leaves CR4.OSXSAVE clear, so an AVX instruction is an invalid opcode for every task. */
struct fpu_registers {
    uint16_t control, status;
    uint8_t  tags, reserved;
    uint16_t opcode;
    uint64_t instruction, data;
    uint32_t mxcsr, mxcsr_mask;
    uint8_t  registers[480];
} __attribute__((aligned(16)));
_Static_assert(sizeof(struct fpu_registers) == 512, "what FXSAVE writes");

static struct fpu_registers kept[MAX_TASKS];

/* What the x86-64 System V ABI has a program start with: every exception masked, the x87
 * at full precision, every register zero. */
static const struct fpu_registers new_program = {.control = 0x037F, .mxcsr = 0x1F80};

static void empty_registers(void) {
    /* FNINIT first: AMD's FXRSTOR leaves the x87's last instruction and data addresses,
     * which are the last task's, unless an exception is pending (CVE-2006-1056). */
    __asm__ volatile ("fninit; " X86_FXRSTOR " %0" : : "m"(new_program));
}

bool arch_fpu_start(struct trapframe *tf) {
    (void)tf;
    x86_fpu_on();
    empty_registers();
    return true;
}

void arch_fpu_save(uint32_t slot) {
    __asm__ volatile (X86_FXSAVE " %0" : "=m"(kept[slot]));
    empty_registers();
    x86_fpu_off();
}

void arch_fpu_load(uint32_t slot) {
    x86_fpu_on();
    __asm__ volatile (X86_FXRSTOR " %0" : : "m"(kept[slot]));
}
