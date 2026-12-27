#include "smp.h"
#include "lapic.h"
#include "cpu.h"
#include "gdt.h"
#include "idt.h"
#include "mmu.h"
#include "clock.h"
#include "console.h"

#define MSR_IA32_APIC_BASE 0x0000001BU
#define MSR_IA32_GS_BASE   0xC0000101U

#define LAPIC_REG_ID       0x0020U
#define LAPIC_REG_EOI      0x00B0U
#define LAPIC_REG_SVR      0x00F0U
#define LAPIC_REG_ICR_LO   0x0300U
#define LAPIC_REG_ICR_HI   0x0310U

#define AP_TRAMPOLINE_ADDR 0x8000ULL
#define AP_MAILBOX_ADDR    0x8F00ULL
#define AP_STACK_SIZE      4096U

struct per_cpu_local {
    uint32_t cpu_idx;
    uint32_t apic_id;
    volatile uint32_t online;
    uint64_t idle_stack_top;
};

struct __attribute__((packed)) ap_mailbox {
    uint64_t stack_top;
    uint64_t entry_fn;
    uint64_t pml4_phys;
    uint32_t cpu_idx;
};

struct __attribute__((packed)) acpi_rsdp {
    char     signature[8];
    uint8_t  checksum;
    char     oem_id[6];
    uint8_t  revision;
    uint32_t rsdt_addr;
    uint32_t length;
    uint64_t xsdt_addr;
    uint8_t  ext_checksum;
    uint8_t  reserved[3];
};

struct __attribute__((packed)) acpi_sdt_hdr {
    char     signature[4];
    uint32_t length;
    uint8_t  revision;
    uint8_t  checksum;
    char     oem_id[6];
    char     oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
};

struct __attribute__((packed)) madt_hdr {
    struct acpi_sdt_hdr hdr;
    uint32_t lapic_addr;
    uint32_t flags;
};

struct __attribute__((packed)) madt_entry_hdr {
    uint8_t type;
    uint8_t length;
};

struct __attribute__((packed)) madt_lapic {
    struct madt_entry_hdr hdr;
    uint8_t  acpi_proc_id;
    uint8_t  apic_id;
    uint32_t flags;
};

extern const uint8_t ap_trampoline_start[];
extern const uint8_t ap_trampoline_end[];

static struct per_cpu_local cpu_locals[EXO_MAX_CPUS];
static uint8_t ap_stacks[EXO_MAX_CPUS][AP_STACK_SIZE] __attribute__((aligned(16)));
static uint32_t detected_cpus = 1;
static volatile uint32_t *lapic_mmio = (volatile uint32_t *)0xFEE00000ULL;

static bool lapic_ready;

bool lapic_bsp_id(uint8_t *id) {
    if (!id || !lapic_ready || cpu_locals[0].apic_id > UINT8_MAX) return false;
    *id = (uint8_t)cpu_locals[0].apic_id;
    return true;
}

static inline uint32_t lapic_read(uint32_t reg) {
    return lapic_mmio[reg / 4U];
}

static inline void lapic_write(uint32_t reg, uint32_t val) {
    lapic_mmio[reg / 4U] = val;
    (void)lapic_mmio[LAPIC_REG_ID / 4U];
}

static void lapic_enable(void) {
    uint64_t base_msr = cpu_read_msr(MSR_IA32_APIC_BASE);
    cpu_write_msr(MSR_IA32_APIC_BASE, base_msr | (1ULL << 11));
    lapic_write(LAPIC_REG_SVR, lapic_read(LAPIC_REG_SVR) | 0x1FFU);
}

static void set_cpu_gs(uint32_t cpu_idx) {
    cpu_write_msr(MSR_IA32_GS_BASE, (uint64_t)&cpu_locals[cpu_idx]);
}

uint32_t arch_cpu_id(void) {
    uint32_t id;
    __asm__ volatile("movl %%gs:0, %0" : "=r"(id));
    return id;
}

uint32_t arch_cpu_count(void) {
    return detected_cpus;
}

bool arch_cpu_online(uint32_t cpu) {
    return cpu < detected_cpus &&
           __atomic_load_n(&cpu_locals[cpu].online, __ATOMIC_ACQUIRE);
}

void arch_send_ipi(uint32_t target_cpu, enum exo_ipi kind) {
    static const uint8_t vectors[] = {
        [EXO_IPI_RESCHEDULE] = LAPIC_VECTOR_RESCHEDULE,
        [EXO_IPI_MAILBOX] = LAPIC_VECTOR_MAILBOX,
    };
    if (!arch_cpu_online(target_cpu)) {
        return;
    }

    uint64_t flags = arch_irq_save();
    uint32_t apic_id = cpu_locals[target_cpu].apic_id;
    while (lapic_read(LAPIC_REG_ICR_LO) & (1U << 12)) {
        arch_cpu_pause();
    }
    lapic_write(LAPIC_REG_ICR_HI, apic_id << 24);
    lapic_write(LAPIC_REG_ICR_LO, (uint32_t)vectors[kind] | (1U << 14));
    arch_irq_restore(flags);
}

void lapic_eoi(void) {
    lapic_write(LAPIC_REG_EOI, 0);
}

uint64_t arch_cpu_idle_stack_top(void) {
    uint32_t cpu_idx = arch_cpu_id();
    if (cpu_idx >= detected_cpus) return 0;
    return cpu_locals[cpu_idx].idle_stack_top;
}

static bool acpi_checksum_ok(const void *ptr, uint32_t len) {
    const uint8_t *p = (const uint8_t *)ptr;
    uint8_t sum = 0;
    for (uint32_t i = 0; i < len; i++) sum = (uint8_t)(sum + p[i]);
    return sum == 0;
}

static uint16_t read_ebda_segment(void) {
    uint16_t segment;
    uintptr_t address = 0x40E;
    __asm__ volatile ("movw (%1), %0" : "=r"(segment) : "r"(address) : "memory");
    return segment;
}

static const struct acpi_rsdp *find_rsdp(void) {
    uint16_t ebda_seg = read_ebda_segment();
    uint64_t ebda = (uint64_t)ebda_seg << 4;
    if (ebda >= 0x80000ULL && ebda < 0xA0000ULL) {
        for (uint64_t addr = ebda; addr + 20 <= ebda + 1024; addr += 16) {
            const struct acpi_rsdp *r = (const struct acpi_rsdp *)addr;
            if (r->signature[0] == 'R' && r->signature[1] == 'S' &&
                r->signature[2] == 'D' && r->signature[3] == ' ' &&
                r->signature[4] == 'P' && r->signature[5] == 'T' &&
                r->signature[6] == 'R' && r->signature[7] == ' ' &&
                acpi_checksum_ok(r, 20)) {
                return r;
            }
        }
    }
    for (uint64_t addr = 0xE0000ULL; addr + 20 <= 0x100000ULL; addr += 16) {
        const struct acpi_rsdp *r = (const struct acpi_rsdp *)addr;
        if (r->signature[0] == 'R' && r->signature[1] == 'S' &&
            r->signature[2] == 'D' && r->signature[3] == ' ' &&
            r->signature[4] == 'P' && r->signature[5] == 'T' &&
            r->signature[6] == 'R' && r->signature[7] == ' ' &&
            acpi_checksum_ok(r, 20)) {
            return r;
        }
    }
    return NULL;
}

static const struct madt_hdr *find_madt(const struct acpi_rsdp *rsdp) {
    if (!rsdp) return NULL;
    if (rsdp->revision >= 2 && rsdp->xsdt_addr != 0 && rsdp->xsdt_addr < 0x40000000ULL) {
        const struct acpi_sdt_hdr *xsdt = (const struct acpi_sdt_hdr *)(uintptr_t)rsdp->xsdt_addr;
        if (acpi_checksum_ok(xsdt, xsdt->length)) {
            uint32_t entries = (xsdt->length - (uint32_t)sizeof(*xsdt)) / 8U;
            const uint64_t *ptrs = (const uint64_t *)((const uint8_t *)xsdt + sizeof(*xsdt));
            for (uint32_t i = 0; i < entries; i++) {
                const struct acpi_sdt_hdr *h = (const struct acpi_sdt_hdr *)(uintptr_t)ptrs[i];
                if (h && h->signature[0] == 'A' && h->signature[1] == 'P' &&
                    h->signature[2] == 'I' && h->signature[3] == 'C' &&
                    acpi_checksum_ok(h, h->length)) {
                    return (const struct madt_hdr *)h;
                }
            }
        }
    }
    if (rsdp->rsdt_addr != 0 && rsdp->rsdt_addr < 0x40000000ULL) {
        const struct acpi_sdt_hdr *rsdt = (const struct acpi_sdt_hdr *)(uintptr_t)rsdp->rsdt_addr;
        if (acpi_checksum_ok(rsdt, rsdt->length)) {
            uint32_t entries = (rsdt->length - (uint32_t)sizeof(*rsdt)) / 4U;
            const uint32_t *ptrs = (const uint32_t *)((const uint8_t *)rsdt + sizeof(*rsdt));
            for (uint32_t i = 0; i < entries; i++) {
                const struct acpi_sdt_hdr *h = (const struct acpi_sdt_hdr *)(uintptr_t)ptrs[i];
                if (h && h->signature[0] == 'A' && h->signature[1] == 'P' &&
                    h->signature[2] == 'I' && h->signature[3] == 'C' &&
                    acpi_checksum_ok(h, h->length)) {
                    return (const struct madt_hdr *)h;
                }
            }
        }
    }
    return NULL;
}

/* The usual INIT-SIPI-SIPI timing, and how long a started CPU gets to report in. */
#define AP_INIT_DELAY_US     10000ULL
#define AP_SIPI_DELAY_US     200ULL
#define AP_ONLINE_TIMEOUT_US 1000000ULL

void ap_entry_c(uint32_t cpu_idx) {
    gdt_init_cpu(cpu_idx, (uint64_t)&ap_stacks[cpu_idx][AP_STACK_SIZE]);
    set_cpu_gs(cpu_idx);
    idt_load_ap();
    cpu_init_ap();
    lapic_enable();

    __atomic_store_n(&cpu_locals[cpu_idx].online, 1, __ATOMIC_RELEASE);

    for (;;) {
        arch_cpu_halt();
    }
}

void arch_smp_init(uint64_t bsp_idle_stack_top) {
    cpu_locals[0].cpu_idx = 0;
    cpu_locals[0].apic_id = 0;
    cpu_locals[0].online  = 1;
    cpu_locals[0].idle_stack_top = bsp_idle_stack_top;
    set_cpu_gs(0);

    struct cpu_info info;
    cpu_detect(&info);
    if (!info.has_apic) {
        kprint("[SMP] Local APIC unavailable; staying on BSP\n");
        return;
    }

    const struct acpi_rsdp *rsdp = find_rsdp();
    const struct madt_hdr *madt  = find_madt(rsdp);
    uint64_t lapic_phys = 0xFEE00000ULL;

    if (madt) {
        lapic_phys = madt->lapic_addr;
    }

    uint64_t k_pml4 = mmu_current_space();
    mmu_map_page(k_pml4, lapic_phys, lapic_phys, MMU_MAP_WRITE | MMU_MAP_NOCACHE);
    lapic_mmio = (volatile uint32_t *)lapic_phys;
    lapic_enable();

    uint32_t bsp_apic_id = lapic_read(LAPIC_REG_ID) >> 24;
    cpu_locals[0].apic_id = bsp_apic_id;
    lapic_ready = true;
    detected_cpus = 1;

    if (madt) {
        const uint8_t *p   = (const uint8_t *)madt + sizeof(struct madt_hdr);
        const uint8_t *end = (const uint8_t *)madt + madt->hdr.length;
        while (p + sizeof(struct madt_entry_hdr) <= end) {
            const struct madt_entry_hdr *eh = (const struct madt_entry_hdr *)p;
            if (eh->length < sizeof(struct madt_entry_hdr) || p + eh->length > end) break;
            if (eh->type == 0 && eh->length >= sizeof(struct madt_lapic)) {
                const struct madt_lapic *la = (const struct madt_lapic *)p;
                if ((la->flags & 1U) && la->apic_id != bsp_apic_id && detected_cpus < EXO_MAX_CPUS) {
                    uint32_t idx = detected_cpus++;
                    cpu_locals[idx].cpu_idx = idx;
                    cpu_locals[idx].apic_id = la->apic_id;
                    cpu_locals[idx].online  = 0;
                    cpu_locals[idx].idle_stack_top = (uint64_t)&ap_stacks[idx][AP_STACK_SIZE];
                }
            }
            p += eh->length;
        }
    }

    kprint("[SMP] Discovered CPUs: ");
    kprint_hex(detected_cpus);
    kprint("\n");

    if (detected_cpus <= 1) return;

    uint8_t *dst = (uint8_t *)AP_TRAMPOLINE_ADDR;
    uint32_t tramp_len = (uint32_t)(ap_trampoline_end - ap_trampoline_start);
    for (uint32_t i = 0; i < tramp_len; i++) {
        dst[i] = ap_trampoline_start[i];
    }

    volatile struct ap_mailbox *mb = (volatile struct ap_mailbox *)AP_MAILBOX_ADDR;
    mb->entry_fn  = (uint64_t)ap_entry_c;
    mb->pml4_phys = k_pml4;

    for (uint32_t i = 1; i < detected_cpus; i++) {
        uint32_t apic_id = cpu_locals[i].apic_id;
        mb->stack_top = (uint64_t)&ap_stacks[i][AP_STACK_SIZE];
        mb->cpu_idx   = i;

        /* INIT IPI */
        lapic_write(LAPIC_REG_ICR_HI, apic_id << 24);
        lapic_write(LAPIC_REG_ICR_LO, 0x00004500U);
        exo_clock_delay_us(AP_INIT_DELAY_US);

        /* Startup SIPI (vector 0x08 -> 0x8000) twice per Intel MP spec */
        for (int sipi = 0; sipi < 2; sipi++) {
            lapic_write(LAPIC_REG_ICR_HI, apic_id << 24);
            lapic_write(LAPIC_REG_ICR_LO, 0x00004608U);
            exo_clock_delay_us(AP_SIPI_DELAY_US);
        }

        uint64_t deadline = exo_clock_deadline_us(AP_ONLINE_TIMEOUT_US);
        for (;;) {
            bool expired = exo_clock_passed(deadline);
            if (__atomic_load_n(&cpu_locals[i].online, __ATOMIC_ACQUIRE) || expired) break;
            arch_cpu_pause();
        }

        if (__atomic_load_n(&cpu_locals[i].online, __ATOMIC_ACQUIRE)) {
            kprint("[SMP] CPU ");
            kprint_hex(i);
            kprint(" online (APIC ID ");
            kprint_hex(apic_id);
            kprint(")\n");
        } else {
            kprint("[SMP] WARNING: CPU ");
            kprint_hex(i);
            kprint(" failed to start\n");
        }
    }
}