#include "memory_map.h"
#include "devicetree/machine_tree.h"

extern uint8_t _kernel_start[];
extern uint8_t _kernel_end[];

/* The entries of a node's "reg": (address, size) pairs, as wide as the node's parent
 * says. Counts *index down through them and fills `out` with the one it reaches. */
static bool reg_region(const struct fdt *fdt, int parent, int node, bool usable, size_t *index,
                       struct memory_region *out) {
    uint32_t address_cells = fdt_cells(fdt, parent, "#address-cells", 2);
    uint32_t size_cells = fdt_cells(fdt, parent, "#size-cells", 1);
    uint32_t len = 0;
    const uint8_t *reg = fdt_property(fdt, node, "reg", &len);
    if (!reg || address_cells < 1 || address_cells > 2 || size_cells < 1 || size_cells > 2)
        return false;
    uint32_t entry = 4 * (address_cells + size_cells);
    for (uint32_t at = 0; len - at >= entry; at += entry) {
        if ((*index)-- != 0) continue;
        *out = (struct memory_region){fdt_number(reg + at, address_cells),
                                      fdt_number(reg + at + 4 * address_cells, size_cells), usable};
        return true;
    }
    return false;
}

/* Region `index` of the machine's memory, in the order the frame allocator applies
 * them: RAM first, then everything in it that is not the kernel's to hand out. */
static bool region_at(const struct fdt *fdt, size_t index, struct memory_region *out) {
    int root = fdt_node(fdt, "/");

    /* RAM: every /memory node. */
    for (int node = fdt_first_child(fdt, root); node >= 0; node = fdt_next_sibling(fdt, node))
        if (fdt_name_is(fdt, node, "memory") && reg_region(fdt, root, node, true, &index, out))
            return true;

    /* What the firmware keeps for itself, in both places a tree can say so: the memory
     * reservation block and the children of /reserved-memory. */
    uint64_t base, len;
    for (uint32_t i = 0; fdt_reservation(fdt, i, &base, &len); i++) {
        if (index-- != 0) continue;
        *out = (struct memory_region){base, len, false};
        return true;
    }
    int reserved = fdt_node(fdt, "/reserved-memory");
    for (int node = fdt_first_child(fdt, reserved); node >= 0; node = fdt_next_sibling(fdt, node))
        if (reg_region(fdt, reserved, node, false, &index, out)) return true;

    /* The device tree itself, and the kernel image with its .bss and boot stack. */
    if (index == 0) {
        *out = (struct memory_region){arch_ptr_phys(fdt->blob), fdt->size, false};
    } else if (index == 1) {
        *out = (struct memory_region){arch_ptr_phys(_kernel_start),
                                      (uint64_t)(_kernel_end - _kernel_start), false};
    } else {
        return false;
    }
    return true;
}

bool arch_memory_next(const struct boot_info *info, size_t *cursor, struct memory_region *out) {
    (void)info; /* the tree is reached through machine_fdt() */
    const struct fdt *fdt = machine_fdt();
    return fdt && region_at(fdt, (*cursor)++, out);
}

uint64_t machine_ram_end(void) {
    const struct fdt *fdt = machine_fdt();
    struct memory_region region;
    uint64_t end = 0;
    /* The usable regions come first. */
    for (size_t index = 0; fdt && region_at(fdt, index, &region) && region.usable; index++)
        if (region.base + region.len > end) end = region.base + region.len;
    return end;
}
