#ifndef _ARCH_X86_32_GDT_LOAD_H_
#define _ARCH_X86_32_GDT_LOAD_H_

#include <stdint.h>
#include "gdt.h"

struct __attribute__((packed)) gdtr {
    uint16_t limit;
    uint32_t base;
};

/* The instructions gdt.c needs, which a program may not run: tests/x86_32_gdt_host_stubs.h
 * replaces them for the host test. */

/* Load the descriptor table, every segment register from it, and the task register. */
static inline void gdt_load(const struct gdtr *gdtr) {
    __asm__ volatile (
        "lgdt %0\n\t"
        "ljmp %1, $1f\n"
        "1:\n\t"
        "mov %w2, %%ss\n\t"
        "mov %w3, %%ds\n\t"
        "mov %w3, %%es\n\t"
        "mov %w4, %%fs\n\t"
        "mov %w5, %%gs\n\t"
        "ltr %w6\n\t"
        :
        : "m"(*gdtr), "i"(GDT_KERNEL_CODE), "r"(GDT_KERNEL_DATA), "r"(USER_DS), "r"(0),
          "r"(GDT_CPU_DATA), "r"(GDT_TSS)
        : "memory");
}

/* Load GS again, for the CPU to read its changed descriptor. */
static inline void gdt_reload_gs(void) {
    __asm__ volatile ("mov %w0, %%gs" : : "r"(GDT_CPU_DATA) : "memory");
}

#endif /* !_ARCH_X86_32_GDT_LOAD_H_ */
