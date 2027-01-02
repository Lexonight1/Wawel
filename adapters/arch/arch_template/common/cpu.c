#include "arch_init.h"
#include "console.h"
#include "context.h"
#include "smp.h"
#include "memory_map.h"
#include "mmu.h"
#include "clock.h"
#include "cpu_local.h"
#include "machine.h"
#include "paging.h"

/* In .data, not .bss: the entry stub fills it before kmain() clears .bss. */
struct boot_info newcpu_boot_info __attribute__((section(".data"))) = {0};
bool newcpu_has_fpu;

static struct fdt fdt;
static bool fdt_opened;

const struct fdt *machine_fdt(void) {
    if (!fdt_opened) fdt_opened = fdt_open(&fdt, arch_phys_ptr((uint64_t)(uintptr_t)newcpu_boot_info.fdt));
    return fdt_opened ? &fdt : 0;
}

/* The kernel's own root page table: what every CPU runs on when it runs no task. */
static page_entry_t kernel_root[PT_ENTRIES] __attribute__((aligned(4096)));

static __attribute__((noreturn)) void cpu_fatal(const char *reason) {
    kprint(reason);
    arch_halt_forever();
}

void arch_cpu_init(void) {
    if (!machine_fdt()) cpu_fatal("[BOOT] FATAL: the kernel was handed no readable device tree.\n");
    uint64_t ram_end = machine_ram_end();
    if (ram_end <= ARCH_RAM_BASE)
        cpu_fatal("[BOOT] FATAL: the device tree describes no memory this kernel can use.\n");
#error "blank: say which CPU this is, and set newcpu_has_fpu"
#error "blank: say whether the kernel is kept off a task's pages outside the access window"
    newcpu_kernel_root_init(kernel_root, ram_end);
    mmu_switch_space(arch_ptr_phys(kernel_root));
#error "blank: paging on, if it is not; stop if this CPU does not have the mode"
}

/* In .bss: the boot CPU is index 0 without anything having been written. */
struct newcpu_cpu newcpu_cpus[EXO_MAX_CPUS];
static uint32_t cpu_count = 1;
/* Where each started CPU waits when it has no task. The boot CPU's is the stack kmain()
 * hands over. */
static uint8_t idle_stacks[EXO_MAX_CPUS][4096] __attribute__((aligned(16)));

#define CPU_START_TIMEOUT_US 1000000ULL /* how long a started CPU gets to report in */

uint32_t arch_cpu_id(void) {
    return newcpu_this_cpu()->index;
}

uint32_t arch_cpu_count(void) {
    return cpu_count;
}

bool arch_cpu_online(uint32_t cpu) {
    return cpu < cpu_count && __atomic_load_n(&newcpu_cpus[cpu].online, __ATOMIC_ACQUIRE);
}

uint64_t arch_cpu_idle_stack_top(void) {
    return newcpu_this_cpu()->idle_stack_top;
}

void newcpu_cpu_setup(void) {
#error "blank: the kernel kept off user pages; floating-point and vector registers off; the counter readable by tasks; the interrupt from other CPUs let through"
}

/* Called by boot_entry.S on a started CPU, on its idle stack. The tick and the devices
 * interrupt the boot CPU only. */
__attribute__((noreturn)) void newcpu_secondary_main(void) {
    mmu_switch_space(arch_ptr_phys(kernel_root));
    newcpu_cpu_setup();
    __atomic_store_n(&newcpu_this_cpu()->online, 1, __ATOMIC_RELEASE);
    arch_enter_idle(newcpu_this_cpu()->idle_stack_top);
}

/* Have the machine start CPU `name` at newcpu_secondary_entry with its structure at hand. */
static bool ask_for_cpu(uint64_t name, struct newcpu_cpu *cpu) {
#error "blank: the firmware's call; false if it refuses, or if this machine has one CPU"
    return false;
}

/* Start CPU `name` as the next one. False if it is refused or does not report in. */
static bool start_cpu(uint64_t name) {
    struct newcpu_cpu *cpu = &newcpu_cpus[cpu_count];
    *cpu = (struct newcpu_cpu){
        .idle_stack_top = (uintptr_t)&idle_stacks[cpu_count][sizeof(idle_stacks[0])],
        .name = name, .index = cpu_count,
    };
    if (!ask_for_cpu(name, cpu)) return false;
    uint64_t deadline = exo_clock_deadline_us(CPU_START_TIMEOUT_US);
    for (;;) {
        bool expired = exo_clock_passed(deadline);
        if (__atomic_load_n(&cpu->online, __ATOMIC_ACQUIRE)) return true;
        if (expired) return false;
        arch_cpu_pause();
    }
}

void arch_smp_init(uint64_t bsp_idle_stack_top) {
    struct newcpu_cpu *boot = newcpu_this_cpu();
    boot->idle_stack_top = bsp_idle_stack_top;
#error "blank: boot->name, as the tree names the CPU this is"
    __atomic_store_n(&boot->online, 1, __ATOMIC_RELEASE);

    const struct fdt *tree = machine_fdt();
    for (int node = fdt_first_child(tree, fdt_node(tree, "/cpus")); node >= 0 && cpu_count < EXO_MAX_CPUS;
         node = fdt_next_sibling(tree, node)) {
        uint64_t name;
        if (!fdt_name_is(tree, node, "cpu") || !fdt_property_number(tree, node, "reg", &name) ||
            name == boot->name) continue;
        if (!start_cpu(name)) {
            /* It may still arrive, into the structure it was given: that slot is not
             * handed to another CPU, so no more are started. */
            kprint("[SMP] A CPU did not start; no more are tried. CPU ");
            kprint_hex(name);
            kprint("\n");
            break;
        }
        cpu_count++;
    }
    kprint("[SMP] CPUs online: ");
    kprint_hex(cpu_count);
    kprint("\n");
}

/* One interrupt carries every reason: the reason is left for the target to read before the
 * interrupt is raised. */
void arch_send_ipi(uint32_t target_cpu, enum exo_ipi kind) {
    if (!arch_cpu_online(target_cpu)) return;
    struct newcpu_cpu *target = &newcpu_cpus[target_cpu];
    __atomic_fetch_or(&target->ipi_reasons, 1U << kind, __ATOMIC_RELEASE);
#error "blank: interrupt target->name, the reason visible to it before"
}

uint64_t arch_irq_save(void) {
#error "blank: interrupts off; were they on?"
    return 0;
}

void arch_irq_restore(uint64_t flags) {
#error "blank: on again, only if they were"
}

void arch_cpu_pause(void) {
#error "blank: the hint for a loop that waits, or nothing"
}

void arch_cpu_halt(void) {
#error "blank: wait for an interrupt"
}

void arch_halt_forever(void) {
#error "blank: interrupts off"
    for (;;) arch_cpu_halt();
}
