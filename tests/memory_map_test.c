/* Host test of the PC's memory map (adapters/arch/x86_common/memory_map.c): what the frame
 * allocator is told, and in what order, from a BIOS E820 table. */
#include <assert.h>
#include <stdio.h>
#include "boot_info.h"
#include "memory_map.h"

static void expect(const struct boot_info *info, size_t *cursor, uint64_t base, uint64_t len,
                   bool usable) {
    struct memory_region region;
    assert(arch_memory_next(info, cursor, &region));
    assert(region.base == base && region.len == len && region.usable == usable);
}

int main(void) {
    struct boot_info info = {.mmap_count = 4, .kernel_phys = 0x100000, .kernel_size = 0x12000};
    info.mmap[0] = (struct e820_entry){.base = 0, .len = 0x9FC00, .type = E820_USABLE};
    info.mmap[1] = (struct e820_entry){.base = 0x9FC00, .len = 0x400, .type = E820_RESERVED};
    info.mmap[2] = (struct e820_entry){.base = 0x100000, .len = 0x7EE0000, .type = E820_USABLE};
    info.mmap[3] = (struct e820_entry){.base = 0x7FE0000, .len = 0x20000, .type = E820_ACPI_NVS};

    /* Usable entries in table order, then the kernel as linked and as loaded, both to be
     * left alone. Entries of any other type are not reported: nothing frees them. */
    struct memory_region region;
    size_t cursor = 0;
    expect(&info, &cursor, 0, 0x9FC00, true);
    expect(&info, &cursor, 0x100000, 0x7EE0000, true);
    expect(&info, &cursor, 0x200000, 0x15000, false); /* _kernel_start.._kernel_end */
    expect(&info, &cursor, 0x100000, 0x12000, false);
    assert(!arch_memory_next(&info, &cursor, &region));
    assert(!arch_memory_next(&info, &cursor, &region));

    /* A count larger than the table is not followed off its end. */
    info.mmap_count = 1000;
    for (int i = 0; i < 64; i++)
        info.mmap[i] = (struct e820_entry){.base = (uint64_t)i << 20, .len = 4096, .type = E820_USABLE};
    cursor = 0;
    unsigned usable = 0, kept = 0;
    while (arch_memory_next(&info, &cursor, &region)) region.usable ? usable++ : kept++;
    assert(usable == 64 && kept == 2);

    puts("PC memory map tests passed");
    return 0;
}
