#include "gdt.h"
#include "size_arch.h"
#include "smp.h"

struct __attribute__((packed)) gdt_entry {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_mid;
    uint8_t  access;
    uint8_t  granularity;
    uint8_t  base_high;
};

struct __attribute__((packed)) tss_descriptor {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_mid;
    uint8_t  access;
    uint8_t  granularity;
    uint8_t  base_high;
    uint32_t base_upper;
    uint32_t reserved;
};

struct __attribute__((packed)) gdtr {
    uint16_t limit;
    uint64_t base;
};

enum { ENTRIES = GDT_CPU_DATA / 8 + 1 };

static struct gdt_entry gdt[EXO_MAX_CPUS][ENTRIES];
static struct tss64 tss[EXO_MAX_CPUS];

static void gdt_set_gate(uint32_t cpu_idx, int idx, uint8_t access, uint8_t gran) {
    gdt[cpu_idx][idx].limit_low   = 0xFFFF;
    gdt[cpu_idx][idx].base_low    = 0;
    gdt[cpu_idx][idx].base_mid    = 0;
    gdt[cpu_idx][idx].access      = access;
    gdt[cpu_idx][idx].granularity = gran;
    gdt[cpu_idx][idx].base_high   = 0;
}

static void gdt_set_tss(uint32_t cpu_idx, int idx, uint64_t base, uint32_t limit) {
    struct tss_descriptor *desc = (struct tss_descriptor *)&gdt[cpu_idx][idx];
    desc->limit_low   = (uint16_t)(limit & 0xFFFF);
    desc->base_low    = (uint16_t)(base & 0xFFFF);
    desc->base_mid    = (uint8_t)((base >> 16) & 0xFF);
    desc->access      = 0x89; /* Present | Available 64-bit TSS (0x9) */
    desc->granularity = (uint8_t)((limit >> 16) & 0x0F);
    desc->base_high   = (uint8_t)((base >> 24) & 0xFF);
    desc->base_upper  = (uint32_t)((base >> 32) & 0xFFFFFFFF);
    desc->reserved    = 0;
}

/* A descriptor has 32 bits for where its segment begins, which is enough: the kernel's
 * image lies below 1 GiB. */
void x86_set_gs(uint32_t cpu_idx, const void *data) {
    uint64_t base = (uint64_t)data;
    struct gdt_entry *entry = &gdt[cpu_idx][GDT_CPU_DATA / 8];
    entry->base_low  = (uint16_t)base;
    entry->base_mid  = (uint8_t)(base >> 16);
    entry->base_high = (uint8_t)(base >> 24);
    __asm__ volatile ("mov %w0, %%gs" : : "r"(GDT_CPU_DATA) : "memory");
}

void tss_set_rsp0_cpu(uint32_t cpu_idx, uint64_t rsp0) {
    if (cpu_idx < EXO_MAX_CPUS) {
        tss[cpu_idx].rsp0 = rsp0;
    }
}

void tss_set_rsp0(uint64_t rsp0) {
    tss_set_rsp0_cpu(arch_cpu_id(), rsp0);
}

void gdt_init_cpu(uint32_t cpu_idx, uint64_t kernel_rsp0) {
    if (cpu_idx >= EXO_MAX_CPUS) return;

    for (int i = 0; i < ENTRIES; i++) {
        gdt[cpu_idx][i] = (struct gdt_entry){0};
    }
    tss[cpu_idx] = (struct tss64){0};
    tss[cpu_idx].rsp0        = kernel_rsp0;
    tss[cpu_idx].iopb_offset = sizeof(struct tss64);

    /* 0x08: Kernel Code (P=1, DPL=0, S=1, Exec/Read, L=1) */
    gdt_set_gate(cpu_idx, 1, 0x9A, 0xAF);
    /* 0x10: Kernel Data (P=1, DPL=0, S=1, Read/Write) */
    gdt_set_gate(cpu_idx, 2, 0x92, 0xCF);
    /* 0x18: User Code   (P=1, DPL=3, S=1, Exec/Read, L=1) */
    gdt_set_gate(cpu_idx, 3, 0xFA, 0xAF);
    /* 0x20: User Data   (P=1, DPL=3, S=1, Read/Write) */
    gdt_set_gate(cpu_idx, 4, 0xF2, 0xCF);
    /* 0x28: 64-bit TSS */
    gdt_set_tss(cpu_idx, 5, (uint64_t)&tss[cpu_idx], sizeof(struct tss64) - 1);
    /* 0x38: This CPU's own data (P=1, DPL=0, S=1, Read/Write); x86_set_gs() says where */
    gdt_set_gate(cpu_idx, GDT_CPU_DATA / 8, 0x92, 0xCF);

    struct gdtr gdtr_val = {
        .limit = sizeof(gdt[cpu_idx]) - 1,
        .base  = (uint64_t)&gdt[cpu_idx][0],
    };

    __asm__ volatile (
        "lgdt %0\n\t"
        "mov $0x10, %%ax\n\t"
        "mov %%ax, %%ds\n\t"
        "mov %%ax, %%es\n\t"
        "mov %%ax, %%fs\n\t"
        "mov %%ax, %%ss\n\t"
        "mov %1, %%gs\n\t"
        "pushq $0x08\n\t"
        "leaq 1f(%%rip), %%rax\n\t"
        "pushq %%rax\n\t"
        "lretq\n\t"
        "1:\n\t"
        "mov $0x28, %%ax\n\t"
        "ltr %%ax\n\t"
        :
        : "m"(gdtr_val), "r"(GDT_CPU_DATA)
        : "rax", "memory"
    );
}

void gdt_init(uint64_t kernel_rsp0) {
    gdt_init_cpu(0, kernel_rsp0);
}
