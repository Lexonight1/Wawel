#include "cpu.h"
#include "console.h"
#include "fpu_switch.h"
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
    uintptr_t cr0;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    return cr0;
}

static inline void write_cr0(uint64_t cr0) {
    __asm__ volatile ("mov %0, %%cr0" : : "r"((uintptr_t)cr0) : "memory");
}

static inline void write_cr4(uint64_t cr4) {
    __asm__ volatile ("mov %0, %%cr4" : : "r"((uintptr_t)cr4) : "memory");
}

uint64_t arch_entropy_counter(void) {
    uint32_t low, high;
    __asm__ volatile ("rdtsc" : "=a"(low), "=d"(high));
    return ((uint64_t)high << 32) | low;
}

/* A register full from RDRAND. It reports an empty result with the carry flag clear,
 * which can happen under load, so it is retried before the generator counts as failed. */
static inline bool rdrand(uintptr_t *out) {
    for (int i = 0; i < 16; i++) {
        uintptr_t value;
        unsigned char ok;
        __asm__ volatile ("rdrand %0; setc %1" : "=r"(value), "=qm"(ok));
        if (ok) {
            *out = value;
            return true;
        }
    }
    return false;
}

/* RDRAND is CPUID.1:ECX bit 30. */
bool arch_entropy_hardware(uint64_t *out) {
    uint32_t eax, ebx, ecx, edx;
    cpuid(1, 0, &eax, &ebx, &ecx, &edx);
    if (!(ecx & (1U << 30))) return false;
    uintptr_t half[sizeof(uint64_t) / sizeof(uintptr_t)];
    for (unsigned i = 0; i < sizeof(half) / sizeof(half[0]); i++)
        if (!rdrand(&half[i])) return false;
    *out = half[0] | (sizeof(half) > sizeof(half[0]) ? (uint64_t)half[sizeof(half) / sizeof(half[0]) - 1] << 32 : 0);
    return true;
}

/* A register's four bytes as text, lowest byte first: how CPUID spells the vendor and the
 * brand. A byte at a time, because the text does not begin where a 32-bit number may. */
static void put_register(char *text, uint32_t value) {
    for (int i = 0; i < 4; i++) text[i] = (char)(value >> (8 * i));
}

void cpu_detect(struct cpu_info *info) {
    uint32_t eax, ebx, ecx, edx;

    *info = (struct cpu_info){0};

    cpuid(0, 0, &eax, &ebx, &ecx, &edx);
    info->max_basic_leaf = eax;

    put_register(&info->vendor[0], ebx);
    put_register(&info->vendor[4], edx);
    put_register(&info->vendor[8], ecx);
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
        for (uint32_t part = 0; part < 3; part++) {
            cpuid(0x80000002u + part, 0, &eax, &ebx, &ecx, &edx);
            char *text = &info->brand[part * 16];
            put_register(text, eax);
            put_register(text + 4, ebx);
            put_register(text + 8, ecx);
            put_register(text + 12, edx);
        }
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

/* This CPU's floating-point registers, for tasks that come to use them: SSE as well as
 * the x87, an unmasked exception of either a fault of the task's own, the wider registers
 * of AVX closed, and all of it off until a task's first use (fpu.c). The PC's firmware
 * leaves the boot CPU and a started one differently, so every bit is set here. */
static void fpu_init(void) {
    write_cr4((x86_read_cr4() | CR4_OSFXSR | CR4_OSXMMEXCPT) & ~CR4_OSXSAVE);
    write_cr0((read_cr0() & ~CR0_EM) | CR0_MP | CR0_NE);
    x86_fpu_off();
}

/* What every CPU has on before it runs a task, the boot CPU and a started one alike: no
 * execution where a page forbids it, read-only pages read-only for the kernel too,
 * alignment checked for a program that asks for it, and neither execution nor an access
 * outside the user-access window where a page is a task's. */
static void protect_this_cpu(const struct cpu_info *info) {
    if (info->has_nx) wrmsr(0xC0000080U, rdmsr(0xC0000080U) | (1ULL << 11));
    write_cr0(read_cr0() | CR0_WP | CR0_AM);
    fpu_init();

    uint64_t cr4 = x86_read_cr4();
    if (info->has_smep) cr4 |= CR4_SMEP;
    if (info->has_smap) cr4 |= CR4_SMAP;
    write_cr4(cr4);
    if (info->has_smap) arch_user_access_end();
}

void cpu_enable_protections(const struct cpu_info *info) {
    protect_this_cpu(info);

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
    protect_this_cpu(&info);
}

uint64_t arch_irq_save(void) {
    uintptr_t eflags;
    __asm__ volatile("pushf; pop %0; cli" : "=r"(eflags) :: "memory");
    return eflags;
}

void arch_irq_restore(uint64_t flags) {
    __asm__ volatile("push %0; popf" :: "r"((uintptr_t)flags) : "memory", "cc");
}

void arch_cpu_pause(void) {
    __asm__ volatile("pause" ::: "memory");
}

void arch_cpu_halt(void) {
    __asm__ volatile("sti; hlt" ::: "memory");
}
