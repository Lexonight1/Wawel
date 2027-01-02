#include "newchip.h"
#include "devices.h"
#include "machine.h"
#include "memory_map.h"

/* NEWCHIP, the machine's interrupt controller for devices. */

bool newchip_init(void) {
#error "blank: find it in machine_fdt(); every line masked; let it interrupt this CPU"
    return false;
}

/* How a tree writes a line in "interrupts" is the controller's own convention. Line 0 means
 * none, and the kernel's books end at EXO_IRQ_LINES. */
uint32_t machine_interrupt_line(const struct fdt *fdt, int node) {
#error "blank"
    return 0;
}

/* A driver has bound the line: only now is it let through. */
bool arch_irq_line_open(uint32_t line) {
#error "blank: false for 0 and for a line the controller does not have"
    return false;
}

uint32_t newchip_claim(void) {
#error "blank: the line, held back from here on. A device keeps its line raised until its driver, a task, has run"
    return 0;
}

bool machine_line_served(uint32_t line) {
#error "blank: let it interrupt again; false for a line the controller does not have"
    return false;
}
