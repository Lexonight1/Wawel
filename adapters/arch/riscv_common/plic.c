#include "plic.h"
#include "cpu_local.h"
#include "csr.h"
#include "devices.h"
#include "exo_config.h"
#include "machine.h"
#include "memory_map.h"

/* Registers, as offsets in bytes (the RISC-V PLIC Specification, "Memory Map"). A
 * context is one privilege mode of one hart: this kernel uses the supervisor context of
 * the hart it runs on. */
#define PLIC_PRIORITY(line)       (4U * (line))
#define PLIC_ENABLE(context)      (0x2000U + 0x80U * (context))    /* one bit a line */
#define PLIC_THRESHOLD(context)   (0x200000U + 0x1000U * (context))
#define PLIC_CLAIM(context)       (0x200004U + 0x1000U * (context)) /* read: claim; write: complete */
#define PLIC_SIZE                 0x4000000U
/* In the tree's "interrupts-extended", the hart's own interrupt that a supervisor
 * context raises: the supervisor external interrupt. */
#define SUPERVISOR_EXTERNAL 9U

static volatile uint32_t *plic; /* 0 until riscv_plic_init() has found one */
static uint32_t context;
static uint32_t lines;          /* the highest line number the controller has */

static volatile uint32_t *reg(uint32_t offset) {
    return plic + offset / 4;
}

/* The "phandle" by which other nodes name the boot hart's own interrupt controller. */
static bool boot_hart_phandle(const struct fdt *fdt, uint64_t *phandle) {
    int cpus = fdt_node(fdt, "/cpus");
    for (int cpu = fdt_first_child(fdt, cpus); cpu >= 0; cpu = fdt_next_sibling(fdt, cpu)) {
        uint64_t hart;
        if (!fdt_name_is(fdt, cpu, "cpu") || !fdt_property_number(fdt, cpu, "reg", &hart) ||
            hart != riscv_boot_info.hart) continue;
        for (int child = fdt_first_child(fdt, cpu); child >= 0; child = fdt_next_sibling(fdt, child))
            if (fdt_property_number(fdt, child, "phandle", phandle)) return true;
    }
    return false;
}

bool riscv_plic_init(void) {
    const struct fdt *fdt = machine_fdt();
    int parent = FDT_NONE;
    int node = fdt ? fdt_next_compatible(fdt, FDT_NONE, "riscv,plic0", &parent) : FDT_NONE;
    uint32_t reg_len = 0, list_len = 0;
    const uint8_t *base_reg = fdt_property(fdt, node, "reg", &reg_len);
    const uint8_t *list = fdt_property(fdt, node, "interrupts-extended", &list_len);
    uint32_t address_cells = fdt_cells(fdt, parent, "#address-cells", 2);
    uint64_t hart_phandle, count;
    if (node < 0 || !base_reg || !list || address_cells < 1 || address_cells > 2 ||
        reg_len < 4 * address_cells || !boot_hart_phandle(fdt, &hart_phandle) ||
        !fdt_property_number(fdt, node, "riscv,ndev", &count)) return false;

    /* The list has one (hart's interrupt controller, its interrupt) pair for each
     * context, in order. */
    uint32_t found = UINT32_MAX;
    for (uint32_t i = 0; 8 * (i + 1) <= list_len; i++)
        if (fdt_number(list + 8 * i, 1) == hart_phandle &&
            fdt_number(list + 8 * i + 4, 1) == SUPERVISOR_EXTERNAL) found = i;
    uint64_t base = fdt_number(base_reg, address_cells);
    /* The kernel reaches devices in the gigabyte below user addresses, and no further. */
    if (found == UINT32_MAX || !base || base > USER_CODE_BASE - PLIC_SIZE) return false;

    plic = arch_phys_ptr(base);
    context = found;
    lines = (uint32_t)count;
    *reg(PLIC_THRESHOLD(context)) = 0; /* any priority above 0 interrupts */
    csr_set(sie, SIE_EXTERNAL);
    return true;
}

/* A device's node names its line as the one number this controller knows it by. */
uint32_t machine_interrupt_line(const struct fdt *fdt, int node) {
    uint64_t line = 0;
    return fdt_property_number(fdt, node, "interrupts", &line) && line <= UINT32_MAX ? (uint32_t)line : 0;
}

bool arch_irq_line_open(uint32_t line) {
    if (!plic || !line || line > lines) return false;
    *reg(PLIC_PRIORITY(line)) = 1;
    *reg(PLIC_ENABLE(context) + 4 * (line / 32)) |= 1U << (line % 32);
    return true;
}

uint32_t riscv_plic_claim(void) {
    return plic ? *reg(PLIC_CLAIM(context)) : 0;
}

bool machine_line_served(uint32_t line) {
    if (!plic || !line || line > lines) return false;
    *reg(PLIC_CLAIM(context)) = line;
    return true;
}
