#include "cpu.h"
#include "console.h"
#include "user_access.h"
#include "entropy.h"

static inline void cpuid(uint32_t leaf, uint32_t subleaf,
                         uint32_t *eax, uint32_t *ebx, uint32_t *ecx, uint32_t *edx) {
    __asm__ volatile (
        "cpuid"
        : "=a"(*eax), "=b"(*ebx), "=c"(*ecx), "=d"(*edx)
        : "a"(leaf), "c"(subleaf)
    );
}

static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ volatile ("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

static inline void wrmsr(uint32_t msr, uint64_t val) {
    __asm__ volatile ("wrmsr" : : "c"(msr), "a"((uint32_t)val), "d"((uint32_t)(val >> 32)));
}

static inline uint64_t read_cr0(void) {
    uint64_t cr0;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    return cr0;
}

static inline void write_cr0(uint64_t cr0) {
    __asm__ volatile ("mov %0, %%cr0" : : "r"(cr0) : "memory");
}

static inline void write_cr4(uint64_t cr4) {
    __asm__ volatile ("mov %0, %%cr4" : : "r"(cr4) : "memory");
}

uint64_t arch_entropy_counter(void) {
    uint32_t low, high;
    __asm__ volatile ("rdtsc" : "=a"(low), "=d"(high));
    return ((uint64_t)high << 32) | low;
}

/* RDRAND is CPUID.1:ECX bit 30. It reports an empty result with the carry flag clear,
 * which can happen under load, so it is retried before the generator counts as failed. */
bool arch_entropy_hardware(uint64_t *out) {
    uint32_t eax, ebx, ecx, edx;
    cpuid(1, 0, &eax, &ebx, &ecx, &edx);
    if (!(ecx & (1U << 30))) return false;
    for (int i = 0; i < 16; i++) {
        uint64_t value;
        unsigned char ok;
        __asm__ volatile ("rdrand %0; setc %1" : "=r"(value), "=qm"(ok));
        if (ok) {
            *out = value;
            return true;
        }
    }
    return false;
}

void cpu_detect(struct cpu_info *info) {
    uint32_t eax, ebx, ecx, edx;

    *info = (struct cpu_info){0};

    cpuid(0, 0, &eax, &ebx, &ecx, &edx);
    info->max_basic_leaf = eax;

    *(uint32_t *)&info->vendor[0] = ebx;
    *(uint32_t *)&info->vendor[4] = edx;
    *(uint32_t *)&info->vendor[8] = ecx;
    info->vendor[12] = '\0';

    if (info->max_basic_leaf >= 1) {
        cpuid(1, 0, &eax, &ebx, &ecx, &edx);
        info->has_apic = (edx & (1u << 9)) != 0;
    }

    if (info->max_basic_leaf >= 7) {
        cpuid(7, 0, &eax, &ebx, &ecx, &edx);
        info->has_smep = (ebx & (1u << 7))  != 0;
        info->has_smap = (ebx & (1u << 20)) != 0;
    }

    cpuid(0x80000000u, 0, &eax, &ebx, &ecx, &edx);
    info->max_ext_leaf = eax;

    if (info->max_ext_leaf >= 0x80000001u) {
        cpuid(0x80000001u, 0, &eax, &ebx, &ecx, &edx);
        info->has_nx = (edx & (1u << 20)) != 0;
        info->has_lm = (edx & (1u << 29)) != 0;
    }

    if (info->max_ext_leaf >= 0x80000004u) {
        uint32_t *brand_u32 = (uint32_t *)info->brand;
        cpuid(0x80000002u, 0, &brand_u32[0], &brand_u32[1], &brand_u32[2], &brand_u32[3]);
        cpuid(0x80000003u, 0, &brand_u32[4], &brand_u32[5], &brand_u32[6], &brand_u32[7]);
        cpuid(0x80000004u, 0, &brand_u32[8], &brand_u32[9], &brand_u32[10], &brand_u32[11]);
        info->brand[48] = '\0';
    }
}

void cpu_print_info(const struct cpu_info *info) {
    kprint("CPU Vendor: ");
    kprint(info->vendor);
    kprint("\nCPU Brand:  ");
    kprint(info->brand[0] ? info->brand : "(unknown)");
    kprint("\nCPU Flags: ");
    if (info->has_lm)   kprint(" LM");
    if (info->has_apic) kprint(" APIC");
    if (info->has_nx)   kprint(" NX");
    if (info->has_smep) kprint(" SMEP");
    if (info->has_smap) kprint(" SMAP");
    kprint("\n");
}

void cpu_enable_protections(const struct cpu_info *info) {
    if (info->has_nx) {
        uint64_t efer = rdmsr(0xC0000080u);
        efer |= (1ULL << 11);
        wrmsr(0xC0000080u, efer);
    }

    uint64_t cr4 = x86_read_cr4();
    if (info->has_smep) cr4 |= CR4_SMEP;
    if (info->has_smap) cr4 |= CR4_SMAP;
    write_cr4(cr4);
    if (info->has_smap) arch_user_access_end();

    kprint("Hardware Protections:");
    if (info->has_nx)   kprint(" [EFER.NXE ON]");
    if (info->has_smep) kprint(" [CR4.SMEP ON]");
    if (info->has_smap) kprint(" [CR4.SMAP ON]");
    kprint("\n");
}

uint64_t cpu_read_msr(uint32_t msr) {
    return rdmsr(msr);
}

void cpu_write_msr(uint32_t msr, uint64_t value) {
    wrmsr(msr, value);
}

void cpu_init_ap(void) {
    struct cpu_info info;
    cpu_detect(&info);

    if (info.has_nx) {
        uint64_t efer = rdmsr(0xC0000080U);
        wrmsr(0xC0000080U, efer | (1ULL << 11));
    }

    uint64_t cr0 = read_cr0();
    cr0 = (cr0 & ~((1ULL << 2) | (1ULL << 3))) |
          (1ULL << 1) | (1ULL << 5) | (1ULL << 16) | (1ULL << 18);
    write_cr0(cr0);

    uint64_t cr4 = x86_read_cr4();
    cr4 |= (1ULL << 9) | (1ULL << 10);
    if (info.has_smep) cr4 |= CR4_SMEP;
    if (info.has_smap) cr4 |= CR4_SMAP;
    write_cr4(cr4);
    if (info.has_smap) arch_user_access_end();
}

uint64_t arch_irq_save(void) {
    uint64_t rflags;
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(rflags) :: "memory");
    return rflags;
}

void arch_irq_restore(uint64_t flags) {
    __asm__ volatile("pushq %0; popfq" :: "r"(flags) : "memory", "cc");
}

void arch_cpu_pause(void) {
    __asm__ volatile("pause" ::: "memory");
}

void arch_cpu_halt(void) {
    __asm__ volatile("sti; hlt" ::: "memory");
}
