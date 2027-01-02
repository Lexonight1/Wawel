#include "console.h"
#include "context.h"
#include "devices.h"
#include "machine.h"
#include "memory_map.h"

/* The kernel's console is the machine's serial port, which it writes itself. Speed and frame
 * are left as the firmware set them, for the terminal at the other end; the receiver is the
 * input driver's, a task (adapters/user/drivers). */
static volatile uint8_t *uart;

#error "blank: the port as the device tree calls it, and its kind (enum exo_device_kind; a new kind is a line there and a driver for its receiver)"
const struct machine_serial machine_serial = {"ns16550a", EXO_DEVICE_SERIAL_16550};

void arch_console_init(void) {
    uint64_t registers;
    uint32_t line;
    if (machine_serial_port(&registers, &line)) {
        uart = arch_phys_ptr(registers);
        return;
    }
#error "blank: a console the firmware has, or some other way to say that there is none"
    arch_halt_forever();
}

void arch_console_putc(char c) {
#error "blank: wait until the port takes a byte, and give it"
}
