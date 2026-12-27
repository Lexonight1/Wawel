#ifndef _ARCH_RISCV64_MACHINE_H_
#define _ARCH_RISCV64_MACHINE_H_

#include <stdbool.h>
#include <stdint.h>
#include "devicetree/fdt.h"

/* What the firmware hands the kernel on RISC-V, as the entry stub (entry.S) stores it.
 * Everything else the boot needs is read from the device tree when it is asked for. To
 * the rest of the kernel struct boot_info is an incomplete type. */
struct boot_info {
    uint64_t    hart; /* the ID of the hart the kernel was entered on */
    const void *fdt;  /* the device tree */
};
extern struct boot_info riscv_boot_info;

/* The device tree, or 0 if the firmware handed over none that can be read. */
const struct fdt *riscv_fdt(void);

/* What every CPU sets for itself before it runs anything: no supervisor access to user
 * pages outside the window, the time CSR readable by tasks, and the interrupt by which
 * another CPU asks for this one let through. */
void riscv_cpu_setup(void);

/* How fast the time CSR counts, once arch_clock_init() has read it from the tree. */
uint64_t riscv_ticks_per_second(void);

/* One past the highest address of RAM the device tree describes; 0 if it describes none
 * that arch_memory_next() can read. */
uint64_t riscv_ram_end(void);

/* The machine's serial port, a 16550 UART, from the device tree: where its registers are
 * and which interrupt line it raises. False if the tree has none whose registers start a
 * page among the device addresses the kernel maps. */
bool riscv_serial_port(uint64_t *registers, uint64_t *line);

/* The virtio transport at device-tree node `node`, a child of `parent`: where its
 * registers are and which interrupt line it raises (0 if the tree names none). False if
 * the registers are not a page among the device addresses the kernel maps. */
bool riscv_virtio_transport(const struct fdt *fdt, int parent, int node, uint64_t *registers,
                            uint32_t *line);

/* Interrupt line `line` has interrupted and is claimed. True if it is the boot disk's:
 * the disk has then been served, and the line may be completed. */
bool riscv_disk_interrupt(uint32_t line);

/* The identity of the volume to boot from: boot_vol=<32 hex digits> among the kernel's
 * arguments (/chosen/bootargs). False if absent, malformed, or all zero. */
bool riscv_boot_volume_id(uint8_t id[16]);

#endif /* !_ARCH_RISCV64_MACHINE_H_ */
