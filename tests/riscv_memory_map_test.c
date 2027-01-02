/* Host test of the RISC-V memory map: the regions the frame allocator is given from a
 * device tree, and their order. The kernel image is where the link line puts it. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "../adapters/arch/arch_common/fdt.c"
#include "fdt_builder.h"
#include "memory_map.h"
#include "machine.h"

extern uint8_t _kernel_start[], _kernel_end[];

static struct fdt tree;
static bool tree_readable;
const struct fdt *machine_fdt(void) { return tree_readable ? &tree : 0; }

/* What QEMU's virt machine and OpenSBI hand over, with a second bank of RAM and a
 * reservation in the header block added. `address_cells` is the root's. */
static void build(uint32_t address_cells, bool with_memory) {
    fdt_build_start();
    begin("");
        prop_cells("#address-cells", &address_cells, 1);
        prop_cells("#size-cells", (uint32_t[]){2}, 1);
        if (with_memory) {
            begin("memory@80000000");
                prop_cells("reg", (uint32_t[]){0, 0x80000000U, 0, 0x8000000,
                                                 1, 0x00000000U, 0, 0x4000000}, 8);
            end();
        }
        begin("memory-controller@1000");  /* not RAM: the name only begins like it */
            prop_cells("reg", (uint32_t[]){0, 0x1000, 0, 0x1000}, 4);
        end();
        begin("reserved-memory");
            prop_cells("#address-cells", (uint32_t[]){2}, 1);
            prop_cells("#size-cells", (uint32_t[]){1}, 1);
            begin("mmode_resv1@80000000"); prop_cells("reg", (uint32_t[]){0, 0x80000000U, 0x40000}, 3); end();
            begin("pool");                 prop_cells("size", (uint32_t[]){0x1000}, 1); end();
            begin("mmode_resv0@80040000"); prop_cells("reg", (uint32_t[]){0, 0x80040000U, 0x20000}, 3); end();
        end();
    end();
    reserve(0x87000000ULL, 0x2000);
    finish();
    tree_readable = fdt_open(&tree, blob);
    assert(tree_readable);
}

static void expect(size_t *cursor, uint64_t base, uint64_t len, bool usable) {
    struct memory_region region;
    assert(arch_memory_next(0, cursor, &region));
    if (region.base != base || region.len != len || region.usable != usable) {
        fprintf(stderr, "region %zu is %#lx+%#lx %s\n", *cursor - 1, (unsigned long)region.base,
                (unsigned long)region.len, region.usable ? "usable" : "reserved");
        abort();
    }
}

int main(void) {
    struct memory_region region;
    size_t cursor = 0;

    /* RAM first, then what is not the kernel's to hand out, so that the later regions
     * decide where they overlap the earlier. */
    build(2, true);
    assert(machine_ram_end() == 0x104000000ULL); /* the end of the higher bank */
    expect(&cursor, 0x80000000ULL, 0x8000000, true);
    expect(&cursor, 0x100000000ULL, 0x4000000, true);
    expect(&cursor, 0x87000000ULL, 0x2000, false);            /* the header's reservation */
    expect(&cursor, 0x80000000ULL, 0x40000, false);           /* /reserved-memory, with its own cells */
    expect(&cursor, 0x80040000ULL, 0x20000, false);
    expect(&cursor, (uint64_t)(uintptr_t)blob, tree.size, false);  /* the tree itself */
    expect(&cursor, 0x200000, 0x15000, false);                /* the kernel image */
    assert(!arch_memory_next(0, &cursor, &region));
    assert(!arch_memory_next(0, &cursor, &region));

    /* No RAM in the tree, RAM described in cells this kernel does not read, or no tree. */
    build(2, false);
    assert(machine_ram_end() == 0);
    build(3, true);
    assert(machine_ram_end() == 0);
    tree_readable = false;
    cursor = 0;
    assert(machine_ram_end() == 0 && !arch_memory_next(0, &cursor, &region));

    puts("RISC-V memory map tests passed");
    return 0;
}
