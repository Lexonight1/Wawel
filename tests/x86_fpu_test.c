/* The PC's floating-point registers, on this host's CPU, as a program of 64 bits and as
 * one of 32, which has eight of SSE's registers where the other has sixteen: what is kept for a task is what
 * it finds again, whatever another did in between, and nothing of it stays in the
 * registers. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../adapters/arch/x86_common/fpu.c"

/* The registers as they are now, written out without changing them: nothing of C comes
 * between, since a copy or a cleared structure goes through these very registers (and the
 * test is built with -mgeneral-regs-only for the same reason). */
static inline __attribute__((always_inline)) void look(struct fpu_registers *at) {
    __asm__ volatile (X86_FXSAVE " %0" : "=m"(*at));
}

/* What the area holds of a task: the x87's eight registers and those of SSE. */
#define SSE_REGISTERS (sizeof(uintptr_t) == 8 ? 16 : 8)
#define REGISTER_BYTES (8U * 16 + SSE_REGISTERS * 16)
#ifdef __x86_64__
#define LOAD_THE_OTHER_EIGHT \
        "movdqu 128(%0), %%xmm8;  movdqu 144(%0), %%xmm9;  movdqu 160(%0), %%xmm10; movdqu 176(%0), %%xmm11\n" \
        "movdqu 192(%0), %%xmm12; movdqu 208(%0), %%xmm13; movdqu 224(%0), %%xmm14; movdqu 240(%0), %%xmm15\n"
#else
#define LOAD_THE_OTHER_EIGHT
#endif

/* A task computes: every SSE register its own, two numbers on the x87's stack, and
 * another rounding for both. */
static void compute(uint8_t seed) {
    uint8_t value[16][16];
    for (int i = 0; i < 16; i++) memset(value[i], seed + i, 16);
    uint32_t mxcsr = 0x1F80 | (uint32_t)(seed & 3) << 13;
    uint16_t control = (uint16_t)(0x037F | (seed & 3) << 10);
    uint64_t number = 0x0101010101010101ULL * seed;
    __asm__ volatile (
        "movdqu 0(%0), %%xmm0;    movdqu 16(%0), %%xmm1;   movdqu 32(%0), %%xmm2;   movdqu 48(%0), %%xmm3\n"
        "movdqu 64(%0), %%xmm4;   movdqu 80(%0), %%xmm5;   movdqu 96(%0), %%xmm6;   movdqu 112(%0), %%xmm7\n"
        LOAD_THE_OTHER_EIGHT
        "ldmxcsr %1; fninit; fldcw %2; fildll %3; fldpi"
        : : "r"(value), "m"(mxcsr), "m"(control), "m"(number), "m"(value));
}

static void require_same(const struct fpu_registers *a, const struct fpu_registers *b) {
    assert(a->control == b->control && a->status == b->status && a->tags == b->tags);
    assert(a->mxcsr == b->mxcsr && !memcmp(a->registers, b->registers, REGISTER_BYTES));
}

/* As a new program finds them, and with no address of the last task's x87 instruction. */
static void require_empty(void) {
    static struct fpu_registers state;
    look(&state);
    assert(state.control == 0x037F && state.mxcsr == 0x1F80 && !state.status && !state.tags);
    assert(!state.opcode && !state.instruction && !state.data);
    for (unsigned i = 0; i < REGISTER_BYTES; i++) assert(!state.registers[i]);
}

static struct fpu_registers first, second, state;

int main(void) {
    compute(0x77); /* what somebody left: a first use finds none of it */
    assert(arch_fpu_start(0) && fpu_is_on);
    require_empty();

    compute(0x21);
    look(&first);
    arch_fpu_save(3);
    assert(!fpu_is_on);
    require_empty();

    assert(arch_fpu_start(0));
    compute(0x42);
    look(&second);
    arch_fpu_save(MAX_TASKS - 1);
    require_empty();
    assert(first.mxcsr != second.mxcsr && first.control != second.control); /* told apart */

    arch_fpu_load(3);
    look(&state);
    assert(fpu_is_on);
    require_same(&state, &first);
    arch_fpu_save(3);
    require_empty();
    arch_fpu_load(MAX_TASKS - 1);
    look(&state);
    require_same(&state, &second);
    arch_fpu_save(MAX_TASKS - 1);

    printf("x86 floating-point registers, %u of SSE: PASS\n", (unsigned)SSE_REGISTERS);
    return 0;
}
