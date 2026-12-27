#include "memory_map.h"
#include "boot_info.h"

extern uint8_t _kernel_start[];
extern uint8_t _kernel_end[];

/* The BIOS map's usable entries, then the kernel twice over as not usable: the image as
 * linked, .bss included, and the image as the boot loader copied it. */
bool arch_memory_next(const struct boot_info *info, size_t *cursor, struct memory_region *out) {
    size_t entries = info->mmap_count < 64 ? info->mmap_count : 64;
    while (*cursor < entries) {
        const struct e820_entry *entry = &info->mmap[(*cursor)++];
        if (entry->type != E820_USABLE) continue;
        *out = (struct memory_region){entry->base, entry->len, true};
        return true;
    }
    if (*cursor == entries) {
        *out = (struct memory_region){(uint64_t)(uintptr_t)_kernel_start,
                                      (uint64_t)(_kernel_end - _kernel_start), false};
    } else if (*cursor == entries + 1) {
        *out = (struct memory_region){info->kernel_phys, info->kernel_size, false};
    } else {
        return false;
    }
    (*cursor)++;
    return true;
}
