#include <stdbool.h>
#include "console.h"
#include "exo_config.h"
#include "machine.h"
#include "memory_map.h"

/* The kernel's console is the machine's serial port, the PL011 UART the device tree
 * names, written by the kernel itself as the PC's kernel writes COM1. Its speed and
 * frame are left as they are: they are what the terminal at the other end is set to. The
 * receiver and the interrupts are not touched here: they are the input driver's, a task.
 *
 * A PL011 sends nothing until it is enabled, and when the emulator loads the kernel
 * itself no firmware has run to do that, so the kernel enables the port and its
 * transmitter if they are not. */
enum { UART_DATA = 0x00 / 4, UART_FLAGS = 0x18 / 4, UART_CONTROL = 0x30 / 4 };
#define UART_FLAG_TX_FULL     (1U << 5)
#define UART_CONTROL_ENABLE   (1U << 0)
#define UART_CONTROL_TRANSMIT (1U << 8)

/* Where QEMU's virt machine has the port: used only when the tree cannot say, to say so. */
#define VIRT_UART 0x09000000ULL

static volatile uint32_t *uart; /* the port's registers */

bool aarch64_serial_port(uint64_t *registers, uint32_t *line) {
    const struct fdt *fdt = machine_fdt();
    int parent = FDT_NONE;
    int node = fdt ? fdt_next_compatible(fdt, FDT_NONE, "arm,pl011", &parent) : FDT_NONE;
    uint32_t address_cells = fdt_cells(fdt, parent, "#address-cells", 2), len = 0;
    const uint8_t *reg = fdt_property(fdt, node, "reg", &len);
    if (node < 0 || !reg || address_cells < 1 || address_cells > 2 || len < 4 * address_cells)
        return false;
    *registers = fdt_number(reg, address_cells);
    *line = machine_interrupt_line(fdt, node);
    return *registers && *registers < USER_CODE_BASE && *registers % ARCH_PAGE_SIZE == 0;
}

void arch_console_init(void) {
    uint64_t registers;
    uint32_t line;
    bool named = aarch64_serial_port(&registers, &line);
    uart = arch_phys_ptr(named ? registers : VIRT_UART);

    uint32_t wanted = UART_CONTROL_ENABLE | UART_CONTROL_TRANSMIT;
    if ((uart[UART_CONTROL] & wanted) != wanted) uart[UART_CONTROL] |= wanted;

    /* Without a tree there is nothing to boot on, and arch_cpu_init() stops for it. This
     * line is so that the stop can be read, on the one machine where it can. */
    if (!named)
        kprint("[BOOT] Console: the device tree names no PL011; writing to QEMU virt's address.\n");
}

void arch_console_putc(char c) {
    while (uart[UART_FLAGS] & UART_FLAG_TX_FULL) {}
    uart[UART_DATA] = (uint8_t)c;
}
