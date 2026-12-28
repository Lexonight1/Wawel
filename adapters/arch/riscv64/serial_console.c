#include <stdbool.h>
#include "console.h"
#include "context.h"
#include "exo_config.h"
#include "machine.h"
#include "memory_map.h"
#include "sbi.h"

/* The kernel's console is the machine's serial port, a 16550 UART that the device tree
 * names, written by the kernel itself as the PC's kernel writes COM1. Its speed and frame
 * are left as the firmware set them: they are what the terminal at the other end was set
 * to, and a PC's kernel sets its own only because nothing has before it. The receiver and
 * the interrupt enable are not touched here: they are the input driver's, a task.
 *
 * If the tree names no such port the kernel prints through the firmware instead (the SBI
 * debug console), and says so. */
enum { UART_TRANSMIT = 0, UART_LINE_STATUS = 5 };
#define UART_TX_EMPTY 0x20

static volatile uint8_t *uart; /* the port's registers; null while the firmware prints for us */

bool riscv_serial_port(uint64_t *registers, uint64_t *line) {
    const struct fdt *fdt = machine_fdt();
    int parent = FDT_NONE;
    int node = fdt ? fdt_next_compatible(fdt, FDT_NONE, "ns16550a", &parent) : FDT_NONE;
    uint32_t address_cells = fdt_cells(fdt, parent, "#address-cells", 2), len = 0;
    const uint8_t *reg = fdt_property(fdt, node, "reg", &len);
    if (node < 0 || !reg || address_cells < 1 || address_cells > 2 || len < 4 * address_cells ||
        !fdt_property_number(fdt, node, "interrupts", line)) return false;
    *registers = fdt_number(reg, address_cells);
    return *registers && *registers < USER_CODE_BASE && *registers % ARCH_PAGE_SIZE == 0;
}

void arch_console_init(void) {
    uint64_t registers, line;
    if (riscv_serial_port(&registers, &line)) {
        uart = arch_phys_ptr(registers);
        return;
    }
    if (sbi_call(SBI_BASE, SBI_BASE_PROBE_EXTENSION, SBI_DEBUG_CONSOLE, 0).value) {
        kprint("[BOOT] Console: the firmware's; the device tree names no serial port.\n");
        return;
    }
    /* No console to report anything on later: say so through the call that older firmware
     * has, and stop here. */
    for (const char *c = "[BOOT] FATAL: no serial port in the device tree and no SBI debug console.\r\n"; *c; c++)
        sbi_call(SBI_LEGACY_PUTCHAR, 0, (unsigned char)*c, 0);
    arch_halt_forever();
}

void arch_console_putc(char c) {
    if (!uart) {
        sbi_call(SBI_DEBUG_CONSOLE, SBI_DEBUG_CONSOLE_WRITE_BYTE, (unsigned char)c, 0);
        return;
    }
    while (!(uart[UART_LINE_STATUS] & UART_TX_EMPTY)) {}
    uart[UART_TRANSMIT] = (uint8_t)c;
}
