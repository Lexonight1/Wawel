#include "arch_init.h"
#include "console.h"
#include "context.h"
#include "smp.h"
#include "memory_map.h"
#include "mmu.h"
#include "clock.h"
#include "cpu_local.h"
#include "csr.h"
#include "machine.h"
#include "paging.h"
#include "sbi.h"

/* In .data, not .bss: the entry stub fills it before kmain() clears .bss. */
struct boot_info riscv_boot_info __attribute__((section(".data"))) = {0};

static struct fdt fdt;
static bool fdt_opened;

const struct fdt *machine_fdt(void) {
    if (!fdt_opened) fdt_opened = fdt_open(&fdt, arch_phys_ptr((uint64_t)(uintptr_t)riscv_boot_info.fdt));
    return fdt_opened ? &fdt : 0;
}

#ifdef EXO_RAM_ALIAS_TEST
uint64_t riscv_ram_alias;
#endif

/* The kernel's own root page table: what every CPU runs on when it runs no task. */
static page_entry_t kernel_root[PT_ENTRIES] __attribute__((aligned(4096)));

static __attribute__((noreturn)) void cpu_fatal(const char *reason) {
    kprint(reason);
    arch_halt_forever();
}

/* The /cpus node of the hart the kernel runs on, or FDT_NONE. */
static int boot_cpu_node(const struct fdt *fdt) {
    int cpus = fdt_node(fdt, "/cpus");
    for (int cpu = fdt_first_child(fdt, cpus); cpu >= 0; cpu = fdt_next_sibling(fdt, cpu)) {
        uint64_t hart;
        if (fdt_name_is(fdt, cpu, "cpu") && fdt_property_number(fdt, cpu, "reg", &hart) &&
            hart == riscv_boot_info.hart) return cpu;
    }
    return FDT_NONE;
}

bool riscv_has_fpu;

/* Does a "riscv,isa" string name the D extension? Its one-letter extensions follow
 * "rv64" or "rv32" and end at the first underscore ("rv64imafdc_zicntr"); g stands for several, d
 * among them. */
static bool isa_has_double(const uint8_t *isa, uint32_t len) {
    for (uint32_t i = 4; i < len && isa[i] && isa[i] != '_'; i++)
        if (isa[i] == 'd' || isa[i] == 'g') return true;
    return false;
}

void arch_cpu_init(void) {
    const struct fdt *fdt = machine_fdt();
    if (!fdt) cpu_fatal("[BOOT] FATAL: the firmware handed over no readable device tree.\n");
    uint64_t ram_end = machine_ram_end();
    if (ram_end <= ARCH_RAM_BASE)
        cpu_fatal("[BOOT] FATAL: the device tree describes no memory this kernel can use.\n");

    uint32_t len = 0;
    const uint8_t *isa = fdt_property(fdt, boot_cpu_node(fdt), "riscv,isa", &len);
    kprint("[CPU] RISC-V hart ");
    kprint_hex(riscv_boot_info.hart);
    kprint(", ");
    if (isa) {
        uint32_t shown = 0;
        while (shown < len && isa[shown] >= 0x20 && isa[shown] < 0x7F) shown++;
        kprint_n((const char *)isa, shown);
        riscv_has_fpu = isa_has_double(isa, len);
    } else {
        kprint("instruction set not stated");
    }
    kprint("\n");

    /* Supervisor mode never executes a user page on RISC-V. It reads and writes one only
     * while sstatus.SUM is set, which the user-access window does and nothing else. */
    csr_clear(sstatus, SSTATUS_SUM);
    kprint("[CPU] Supervisor access to user pages: off outside the access window (sstatus.SUM)\n");

    /* The firmware enters the kernel with paging off. The kernel's own address space
     * maps what it was using anyway, at the same addresses, so nothing moves when it is
     * turned on. A CPU without this paging mode leaves the register as it was. */
    riscv_kernel_root_init(kernel_root, ram_end);
    mmu_switch_space(arch_ptr_phys(kernel_root));
    if (mmu_current_space() != arch_ptr_phys(kernel_root))
        cpu_fatal("[BOOT] FATAL: this CPU has no " PAGING_NAME " paging.\n");
#ifdef EXO_RAM_ALIAS_TEST
    /* From here RAM is reached through its alias alone: the tree is opened again there. */
    riscv_ram_alias = RISCV_RAM_ALIAS;
    fdt_opened = false;
    kprint("[RAM ALIAS TEST] RAM is unmapped at its own addresses outside the kernel's image.\n");
#endif
    kprint("[CPU] Paging on (" PAGING_NAME "): RAM and devices at their own addresses, user addresses empty\n");
}

/* In .bss, which kmain() clears: the boot CPU is index 0 without anything having been
 * written. The others are filled in as arch_smp_init() starts them. */
struct riscv_cpu riscv_cpus[EXO_MAX_CPUS];
static uint32_t cpu_count = 1;
/* Where each started CPU waits when it has no task. The boot CPU's is the stack kmain()
 * hands over. */
static uint8_t idle_stacks[EXO_MAX_CPUS][4096] __attribute__((aligned(16)));

#define HART_START_TIMEOUT_US 1000000ULL /* how long a started hart gets to report in */

extern void riscv_secondary_entry(void);

uint32_t arch_cpu_id(void) {
    return riscv_this_cpu()->index;
}

uint32_t arch_cpu_count(void) {
    return cpu_count;
}

bool arch_cpu_online(uint32_t cpu) {
    return cpu < cpu_count && __atomic_load_n(&riscv_cpus[cpu].online, __ATOMIC_ACQUIRE);
}

uint64_t arch_cpu_idle_stack_top(void) {
    return riscv_this_cpu()->idle_stack_top;
}

void riscv_cpu_setup(void) {
    /* The firmware may leave the floating-point and vector registers on. They are off
     * until a task first uses the former (fpu.c); nobody is given the latter. */
    csr_clear(sstatus, SSTATUS_SUM | SSTATUS_FS | SSTATUS_VS);
    /* A task reads the time CSR for itself (exo_arch_cycles() in the SDK). */
    csr_write(scounteren, SCOUNTEREN_TIME);
    csr_set(sie, SIE_SOFTWARE);
}

/* Called by boot_entry.S on a hart the boot hart has started, on that hart's idle stack. The
 * timer and the devices interrupt the boot hart only, as the tick does on a PC: this
 * hart is asked for through its software interrupt. */
__attribute__((noreturn)) void riscv_secondary_main(void) {
    mmu_switch_space(arch_ptr_phys(kernel_root));
    riscv_cpu_setup();
    __atomic_store_n(&riscv_this_cpu()->online, 1, __ATOMIC_RELEASE);
    arch_enter_idle(riscv_this_cpu()->idle_stack_top);
}

/* Start hart `hart` as the next CPU. False if the firmware refuses or the hart does not
 * report in. */
static bool start_hart(uint64_t hart) {
    struct riscv_cpu *cpu = &riscv_cpus[cpu_count];
    *cpu = (struct riscv_cpu){
        .idle_stack_top = (uintptr_t)&idle_stacks[cpu_count][sizeof(idle_stacks[0])],
        .hart = hart, .index = cpu_count,
    };
    if (sbi_call3(SBI_HART_STATE, SBI_HART_START, hart, arch_ptr_phys(riscv_secondary_entry),
                  (uintptr_t)cpu).error) return false;
    uint64_t deadline = exo_clock_deadline_us(HART_START_TIMEOUT_US);
    for (;;) {
        bool expired = exo_clock_passed(deadline);
        if (__atomic_load_n(&cpu->online, __ATOMIC_ACQUIRE)) return true;
        if (expired) return false;
        arch_cpu_pause();
    }
}

void arch_smp_init(uint64_t bsp_idle_stack_top) {
    struct riscv_cpu *boot = riscv_this_cpu();
    boot->idle_stack_top = bsp_idle_stack_top;
    boot->hart = riscv_boot_info.hart;
    __atomic_store_n(&boot->online, 1, __ATOMIC_RELEASE);

    const struct fdt *fdt = machine_fdt();
    bool can_start = sbi_call(SBI_BASE, SBI_BASE_PROBE_EXTENSION, SBI_HART_STATE, 0).value &&
                     sbi_call(SBI_BASE, SBI_BASE_PROBE_EXTENSION, SBI_IPI, 0).value;
    if (!can_start) kprint("[SMP] The firmware cannot start or interrupt other harts; staying on one CPU.\n");
    int cpus = fdt_node(fdt, "/cpus");
    for (int node = fdt_first_child(fdt, cpus); can_start && node >= 0 && cpu_count < EXO_MAX_CPUS;
         node = fdt_next_sibling(fdt, node)) {
        uint64_t hart;
        if (!fdt_name_is(fdt, node, "cpu") || !fdt_property_number(fdt, node, "reg", &hart) ||
            hart == boot->hart) continue;
        if (start_hart(hart)) {
            cpu_count++;
        } else {
            /* It may still arrive, into the structure it was given: that slot is not
             * handed to another hart, so no more are started. */
            kprint("[SMP] A hart did not start; no more are tried. Hart ");
            kprint_hex(hart);
            kprint("\n");
            break;
        }
    }
    kprint("[SMP] CPUs online: ");
    kprint_hex(cpu_count);
    kprint("\n");
}

/* One software interrupt carries every reason: the reason is left for the target to
 * read before the firmware is asked to raise it. */
void arch_send_ipi(uint32_t target_cpu, enum exo_ipi kind) {
    if (!arch_cpu_online(target_cpu)) return;
    struct riscv_cpu *target = &riscv_cpus[target_cpu];
    __atomic_fetch_or(&target->ipi_reasons, 1U << kind, __ATOMIC_RELEASE);
    sbi_call(SBI_IPI, SBI_IPI_SEND, 1, target->hart);
}

uint64_t arch_irq_save(void) {
    return csr_read_clear(sstatus, SSTATUS_SIE) & SSTATUS_SIE;
}

void arch_irq_restore(uint64_t flags) {
    if (flags) csr_set(sstatus, SSTATUS_SIE);
}

/* The PAUSE hint (Zihintpause) by its encoding: an instruction without effect on a CPU
 * that lacks the extension, and no -march to depend on. */
void arch_cpu_pause(void) {
    __asm__ volatile (".4byte 0x0100000f");
}

void arch_cpu_halt(void) {
    __asm__ volatile ("wfi");
}

void arch_halt_forever(void) {
    csr_clear(sstatus, SSTATUS_SIE);
    csr_write(sie, 0);
    for (;;) __asm__ volatile ("wfi");
}
