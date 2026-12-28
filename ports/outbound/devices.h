#ifndef _PORTS_OUTBOUND_DEVICES_H_
#define _PORTS_OUTBOUND_DEVICES_H_

#include <stdbool.h>
#include <stdint.h>

/* What the machine has that a task may drive: the architecture says which devices there
 * are, and nothing about what should be done with them. The first task (init) reads the
 * list with SYS_DEVICES and decides: which device the console is typed on, which is the
 * display, which driver gets which. The kernel's own devices, the boot disk and the port
 * its console writes to as far as it writes it, are driven by the kernel; a disk is not
 * in the list at all. */
enum exo_device_kind {
    EXO_DEVICE_NONE = 0,
    EXO_DEVICE_PS2_KEYBOARD, /* a PC's: an interrupt line; its ports go with the line */
    EXO_DEVICE_VGA_TEXT,     /* a PC's display: the page of its text cells */
    EXO_DEVICE_SERIAL_16550, /* a 16550 UART's registers and line: the receiver is a task's */
    EXO_DEVICE_VIRTIO_MMIO,  /* a virtio device behind the memory-mapped transport, which
                              * says itself what it is (its device ID register) */
    EXO_DEVICE_SERIAL_PL011, /* a PL011 UART's registers and line: the receiver is a task's */
};

/* Copied to user programs as it is. */
struct exo_device {
    uint32_t kind;      /* enum exo_device_kind */
    uint32_t irq_line;  /* the interrupt line it raises; 0 if it has none */
    uint64_t registers; /* the physical address of its registers; 0 if it has none. They need
                         * not start a page: a task binds the page they are in and adds
                         * the offset (exo_registers_at() in the SDK) */
};
_Static_assert(sizeof(struct exo_device) == 16, "copied to user programs: no padding");

/* The machine's devices, one at a time: start with *cursor = 0; false when none is left. */
bool arch_device_next(unsigned *cursor, struct exo_device *out);

/* A driver has bound interrupt line `line`: let it through from now on, so that it
 * reaches exo_irq_notify(). False if the machine routes no such line to tasks. */
bool arch_irq_line_open(uint32_t line);

#endif /* !_PORTS_OUTBOUND_DEVICES_H_ */
