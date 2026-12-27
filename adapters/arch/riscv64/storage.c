#include "arch_init.h"
#include "block.h"
#include "console.h"
#include "exo_config.h"
#include "machine.h"
#include "memory_map.h"
#include "plic.h"
#include "virtio/virtio_blk.h"

/* The machine's disks: the block devices behind the virtio transports that the device
 * tree lists ("virtio,mmio" nodes; QEMU's virt machine has eight, most of them empty).
 * Each is offered to the block layer as a disk the kernel might have been booted from. */
static struct virtio_blk disks[BLOCK_MAX_CANDIDATES];
static uint32_t disk_lines[BLOCK_MAX_CANDIDATES]; /* each disk's interrupt line; 0 if the tree names none */
static unsigned disk_count;
/* The one disk whose interrupt the kernel serves, and its line: the boot disk, once the
 * block layer has switched it to interrupts. */
static struct virtio_blk *irq_disk;
static uint32_t irq_line;

bool riscv_virtio_transport(const struct fdt *fdt, int parent, int node, uint64_t *registers,
                            uint32_t *line) {
    /* The registers' address is in the parent's cell counts. */
    uint32_t address_cells = fdt_cells(fdt, parent, "#address-cells", 2), len = 0;
    const uint8_t *reg = fdt_property(fdt, node, "reg", &len);
    uint64_t interrupt = 0;
    if (!reg || address_cells < 1 || address_cells > 2 || len < 4 * address_cells) return false;
    if (!fdt_property_number(fdt, node, "interrupts", &interrupt) || interrupt > UINT32_MAX) interrupt = 0;
    *registers = fdt_number(reg, address_cells);
    *line = (uint32_t)interrupt;
    return *registers && *registers < USER_CODE_BASE && *registers % ARCH_PAGE_SIZE == 0;
}

/* The transport at `node`: a boot-disk candidate if a disk is behind it. */
static void probe_transport(const struct fdt *fdt, int parent, int node) {
    uint64_t base;
    uint32_t line;
    /* Registers the kernel has not mapped, or one disk more than the block layer keeps
     * apart: something that may be a disk was left unexamined. */
    if (!riscv_virtio_transport(fdt, parent, node, &base, &line) || disk_count == BLOCK_MAX_CANDIDATES) {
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
    if (riscv_plic_enable(line)) return true;
    irq_disk = 0;
    irq_line = 0;
    return false;
}

bool riscv_disk_interrupt(uint32_t line) {
    if (!line || line != irq_line) return false;
    virtio_blk_interrupt(irq_disk);
    return true;
}

void arch_storage_discover(const struct boot_info *info) {
    (void)info; /* the tree is reached through riscv_fdt() */
    const struct fdt *fdt = riscv_fdt();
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
