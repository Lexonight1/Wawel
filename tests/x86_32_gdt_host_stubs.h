/* Stands in for adapters/arch/x86_32/include/gdt_load.h in the host test of the 32-bit
 * PC's descriptors: a program may not load them, so the test keeps what would have been. */
#ifndef _ARCH_X86_32_GDT_LOAD_H_
#define _ARCH_X86_32_GDT_LOAD_H_

#include <stdint.h>

struct __attribute__((packed)) gdtr {
    uint16_t limit;
    uint32_t base;
};

static struct gdtr loaded;
static unsigned gs_loads;

static inline void gdt_load(const struct gdtr *gdtr) { loaded = *gdtr; }
static inline void gdt_reload_gs(void) { gs_loads++; }

#endif
