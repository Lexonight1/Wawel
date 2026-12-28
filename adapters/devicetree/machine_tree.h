#ifndef _ADAPTERS_DEVICETREE_MACHINE_TREE_H_
#define _ADAPTERS_DEVICETREE_MACHINE_TREE_H_

#include <stdbool.h>
#include <stdint.h>
#include "devicetree/fdt.h"

/* A machine that describes itself with a device tree. What its boot takes from the tree
 * is the same whatever CPU it has: its memory, the seed its firmware left it, and the
 * name of the volume to boot from. That code is here, once, for every such machine
 * (tree_memory_map.c, tree_entropy.c, tree_boot_volume.c, which implement the ports'
 * arch_memory_next(), arch_entropy_hardware(), arch_boot_identity_present() and
 * arch_boot_disk_check()). So are its disks, which on these machines are virtio devices
 * the tree lists (tree_storage.c: arch_storage_discover()). The architecture says two
 * things: where the tree is, and how the tree writes an interrupt line. */

/* The architecture's: the machine's device tree, or 0 if it was handed none that can be
 * read. */
const struct fdt *machine_fdt(void);

/* The architecture's: the interrupt line the device at `node` raises, as the number its
 * interrupt controller knows the line by; 0 if the node names none this kernel can use.
 * How a tree writes a line ("interrupts") is the controller's own convention. */
uint32_t machine_interrupt_line(const struct fdt *fdt, int node);

/* The virtio transport at device-tree node `node`, a child of `parent`: where its
 * registers are and which interrupt line it raises (0 if the tree names none). False if
 * the registers are not among the device addresses the kernel maps. They need not start
 * a page: a caller that hands them to a task as a page asks that itself. */
bool machine_virtio_transport(const struct fdt *fdt, int parent, int node, uint64_t *registers,
                              uint32_t *line);

/* The machine's virtio devices that tasks may drive, one at a time: every transport
 * with a device behind it that is not a disk. Start with *looked_at = 0; false when
 * none is left. The architecture's arch_device_next() adds what else its machine has. */
struct exo_device;
bool machine_virtio_device_next(unsigned *looked_at, struct exo_device *out);

/* Interrupt line `line` has interrupted. True if it is the boot disk's: the disk has
 * then been served, and the architecture may let the line interrupt again. */
bool machine_disk_interrupt(uint32_t line);

/* One past the highest address of RAM the device tree describes; 0 if it describes none
 * that arch_memory_next() can read. */
uint64_t machine_ram_end(void);

/* The identity of the volume to boot from: boot_vol=<32 hex digits> among the kernel's
 * arguments (/chosen/bootargs). False if absent, malformed, or all zero. */
bool machine_boot_volume_id(uint8_t id[16]);

#endif /* !_ADAPTERS_DEVICETREE_MACHINE_TREE_H_ */
