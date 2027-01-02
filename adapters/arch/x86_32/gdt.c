#include "gdt.h"
#include "gdt_load.h"
#include "size_arch.h"
#include "smp.h"

/* A segment descriptor (Intel SDM, volume 3, "Segment Descriptors"). */
struct __attribute__((packed)) gdt_entry {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_mid;
    uint8_t  access;
    uint8_t  limit_high_and_flags;
    uint8_t  base_high;
};

enum { ENTRIES = GDT_CPU_DATA / 8 + 1 };

/* Present, and then: code that may be read or data that may be written, for the kernel
 * or for user mode; a task-state segment that is not in use. */
#define KERNEL_CODE 0x9A
#define KERNEL_DATA 0x92
#define USER_CODE   0xFA
#define USER_DATA   0xF2
#define TSS_FREE    0x89

#define BYTES    0x0 /* the limit is in bytes */
#define PAGES_32 0xC /* the limit is in pages, and the segment is a 32-bit one */
#define ALL_4_GIB 0xFFFFF

static struct gdt_entry gdt[EXO_MAX_CPUS][ENTRIES];
static struct tss32 tss[EXO_MAX_CPUS];

static void gdt_set(uint32_t cpu_idx, unsigned selector, uint32_t base, uint32_t limit,
                    uint8_t access, uint8_t flags) {
    gdt[cpu_idx][selector / 8] = (struct gdt_entry){
        .limit_low = (uint16_t)limit,
        .base_low = (uint16_t)base,
        .base_mid = (uint8_t)(base >> 16),
        .access = access,
        .limit_high_and_flags = (uint8_t)(flags << 4 | (limit >> 16 & 0xF)),
        .base_high = (uint8_t)(base >> 24),
    };
}

void tss_set_kernel_stack(uint64_t kernel_stack_top) {
    uint32_t cpu_idx = arch_cpu_id();
    if (cpu_idx < EXO_MAX_CPUS) tss[cpu_idx].esp0 = (uint32_t)kernel_stack_top;
}

void x86_set_gs(uint32_t cpu_idx, const void *data) {
    gdt_set(cpu_idx, GDT_CPU_DATA, (uint32_t)(uintptr_t)data, 0xFFF, KERNEL_DATA, BYTES);
    gdt_reload_gs();
}

/* Every segment but this CPU's own data is all 4 GiB from 0: what protects memory is
 * paging. In the kernel too DS and ES hold the user's data segment, as trap_entry.S
 * leaves them on every entry, so a return to user mode has nothing to load. */
void gdt_init_cpu(uint32_t cpu_idx, uint64_t kernel_stack_top) {
    if (cpu_idx >= EXO_MAX_CPUS) return;

    tss[cpu_idx] = (struct tss32){
        .esp0 = (uint32_t)kernel_stack_top,
        .ss0 = GDT_KERNEL_DATA,
        .iopb_offset = sizeof(struct tss32), /* beyond its end: no port is allowed */
    };
    gdt[cpu_idx][0] = (struct gdt_entry){0};
    gdt_set(cpu_idx, GDT_KERNEL_CODE, 0, ALL_4_GIB, KERNEL_CODE, PAGES_32);
    gdt_set(cpu_idx, GDT_KERNEL_DATA, 0, ALL_4_GIB, KERNEL_DATA, PAGES_32);
    gdt_set(cpu_idx, GDT_USER_CODE, 0, ALL_4_GIB, USER_CODE, PAGES_32);
    gdt_set(cpu_idx, GDT_USER_DATA, 0, ALL_4_GIB, USER_DATA, PAGES_32);
    gdt_set(cpu_idx, GDT_TSS, (uint32_t)(uintptr_t)&tss[cpu_idx], sizeof(struct tss32) - 1, TSS_FREE, BYTES);
    gdt_set(cpu_idx, GDT_CPU_DATA, 0, ALL_4_GIB, KERNEL_DATA, PAGES_32); /* until x86_set_gs() */

    struct gdtr gdtr = {.limit = sizeof(gdt[cpu_idx]) - 1, .base = (uint32_t)(uintptr_t)gdt[cpu_idx]};
    gdt_load(&gdtr);
}

void gdt_init(uint64_t kernel_stack_top) {
    gdt_init_cpu(0, kernel_stack_top);
}
