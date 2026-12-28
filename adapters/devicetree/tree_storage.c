#include "arch_init.h"
#include "block.h"
#include "console.h"
#include "devices.h"
#include "exo_config.h"
#include "memory_map.h"
#include "devicetree/machine_tree.h"
#include "virtio/virtio_blk.h"

/* The disks of a machine that describes itself with a device tree: the block devices
 * behind the virtio transports the tree lists ("virtio,mmio" nodes; QEMU's virt machines
 * have eight of them on RISC-V and thirty-two on ARM, most of them empty). Each is
 * offered to the block layer as a disk the kernel might have been booted from. The
 * architecture says how its tree writes an interrupt line (machine_interrupt_line()) and
 * lets one through at its controller (arch_irq_line_open()); nothing else here is its. */
static struct virtio_blk disks[BLOCK_MAX_CANDIDATES];
static uint32_t disk_lines[BLOCK_MAX_CANDIDATES]; /* each disk's interrupt line; 0 if the tree names none */
static unsigned disk_count;
/* The one disk whose interrupt the kernel serves, and its line: the boot disk, once the
 * block layer has switched it to interrupts. */
static struct virtio_blk *irq_disk;
static uint32_t irq_line;

bool machine_virtio_transport(const struct fdt *fdt, int parent, int node, uint64_t *registers,
                              uint32_t *line) {
    /* The registers' address is in the parent's cell counts. */
    uint32_t address_cells = fdt_cells(fdt, parent, "#address-cells", 2), len = 0;
    const uint8_t *reg = fdt_property(fdt, node, "reg", &len);
    if (!reg || address_cells < 1 || address_cells > 2 || len < 4 * address_cells) return false;
    *registers = fdt_number(reg, address_cells);
    *line = machine_interrupt_line(fdt, node);
    /* Not "at the start of a page": QEMU's ARM machine has eight transports to a page,
     * 0x200 apart, where its RISC-V machine has one. The kernel's driver needs registers
     * it has mapped and can read as 32-bit words, and no more. */
    return *registers && *registers < USER_CODE_BASE && *registers % sizeof(uint32_t) == 0;
}

/* The transport at `node`: a boot-disk candidate if a disk is behind it. */
static void probe_transport(const struct fdt *fdt, int parent, int node) {
    uint64_t base;
    uint32_t line;
    /* Registers the kernel has not mapped, or one disk more than the block layer keeps
     * apart: something that may be a disk was left unexamined. */
    if (!machine_virtio_transport(fdt, parent, node, &base, &line) || disk_count == BLOCK_MAX_CANDIDATES) {
        kprint("[BLOCK] A virtio transport could not be examined.\n");
        block_candidates_mark_incomplete();
        return;
    }
    struct virtio_blk *disk = &disks[disk_count];
    switch (virtio_blk_probe(disk, arch_phys_ptr(base))) {
    case VIRTIO_BLK_ABSENT:
        break;
    case VIRTIO_BLK_UNUSABLE:
        kprint("[BLOCK] Uninspectable virtio disk (a legacy transport, or a device that failed).\n");
        block_report_uninspectable();
        break;
    case VIRTIO_BLK_READY:
        disk_lines[disk_count] = line;
        if (block_candidate_add(&disk->ops, disk)) disk_count++;
        else kprint("[BLOCK] Could not register virtio disk.\n");
        break;
    }
}

bool virtio_blk_listen(struct virtio_blk *dev) {
    uint32_t line = disk_lines[dev - disks];
    if (irq_disk || !line) return false;
    irq_disk = dev;
    irq_line = line;
    if (arch_irq_line_open(line)) return true;
    irq_disk = 0;
    irq_line = 0;
    return false;
}

bool machine_disk_interrupt(uint32_t line) {
    if (!line || line != irq_line) return false;
    virtio_blk_interrupt(irq_disk);
    return true;
}

void arch_storage_discover(const struct boot_info *info) {
    (void)info; /* the tree is reached through machine_fdt() */
    const struct fdt *fdt = machine_fdt();
    int parent = FDT_NONE;
    disk_count = 0;
    irq_disk = 0;
    irq_line = 0;
    for (int node = FDT_NONE; fdt && (node = fdt_next_compatible(fdt, node, "virtio,mmio", &parent)) >= 0;)
        probe_transport(fdt, parent, node);
    kprint("[BLOCK] virtio disks found: ");
    kprint_hex(disk_count);
    kprint("\n");
}
