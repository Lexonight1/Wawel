/* Calls the kernel with every segment register and flag a program may change set against it
 * (tests/segment_qemu.py): GS, where a kernel of the PC finds the number of the CPU it runs
 * on; the direction flag, which turns string instructions round; and AC, which opens the
 * kernel's window to user memory on a CPU with SMAP. For the PC only, in either CPU mode. */
#include "exo_user.h"

#define HOSTILE_FLAGS 0x40400UL /* AC and DF */
#define ROUNDS 2000U

/* The call of `number` on `text`, the flags and GS set just before it and the flags put
 * back just after it, since the compiler's own code relies on them. */
static uint64_t hostile_call(uint64_t number, const char *text, uint16_t selector) {
#ifdef __x86_64__
    uint64_t result = number;
    __asm__ volatile (
        "mov %w[selector], %%gs\n mov %w[selector], %%fs\n"
        "mov %w[selector], %%ds\n mov %w[selector], %%es\n"
        "pushfq\n orq %[flags], (%%rsp)\n popfq\n"
        "int $0x80\n"
        "pushfq\n andq %[clear], (%%rsp)\n popfq"
        : "+a"(result)
        : "D"(text), [selector] "r"(selector), [flags] "i"(HOSTILE_FLAGS), [clear] "i"(~HOSTILE_FLAGS)
        : "rcx", "rdx", "rsi", "r8", "r9", "r10", "r11", "memory", "cc");
    return result;
#else
    /* DS and ES have to reach the program's own memory in this mode: they stay. */
    uint64_t block[4] = {(uintptr_t)text};
    uint64_t result;
    __asm__ volatile (
        "mov %w[selector], %%gs\n mov %w[selector], %%fs\n"
        "pushfl\n orl %[flags], (%%esp)\n popfl\n"
        "int $0x80\n"
        "pushfl\n andl %[clear], (%%esp)\n popfl"
        : "=A"(result)
        : "a"((uint32_t)number), "c"(block), [selector] "S"((uint32_t)selector),
          [flags] "i"(HOSTILE_FLAGS), [clear] "i"(~HOSTILE_FLAGS)
        : "memory", "cc");
    return result;
#endif
}

static __attribute__((noreturn)) void fail(const char *line) {
    sys_print(line);
    sys_exit(1);
}

__attribute__((section(".text.entry"), noreturn, no_stack_protector))
void _start(void) {
    uint64_t me = sys_getpid();
    sys_print("[SEGMENT TEST] calling with GS, AC and DF set against the kernel\n");
    static const uint16_t selectors[] = {0, 3, 0x23, 0x1B}; /* none, and a program's own two */
    for (uint32_t round = 0; round < ROUNDS; round++)
        if (hostile_call(SYS_GETPID, "", selectors[round % 4]) != me)
            fail("[SEGMENT TEST] FAIL: the kernel took the caller for another task\n");
    /* The kernel copies what it prints: backwards, if it kept the caller's direction. */
    hostile_call(SYS_PRINT, "[SEGMENT TEST] printed with the direction flag set\n", 0);

    /* Interrupts come as well: several ticks with GS empty. */
    uint64_t deadline = exo_deadline_ms(60);
    while (!exo_deadline_passed(deadline))
        for (uint32_t spin = 0; spin < 100000; spin++)
            __asm__ volatile ("mov %w0, %%gs" : : "r"(0) : "memory");
    sys_print("[SEGMENT TEST] PASS\n");
    sys_exit(0);
}
