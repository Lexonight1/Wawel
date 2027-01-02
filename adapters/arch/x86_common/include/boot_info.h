#ifndef _ARCH_X86_COMMON_BOOT_INFO_H_
#define _ARCH_X86_COMMON_BOOT_INFO_H_

/* What the PC's Stage 2 boot loader leaves for the kernel (adapters/boot/boot.inc is the
 * same layout in assembly): the BIOS memory map and the identity of the disk it booted
 * from. Only this adapter reads it; to the rest of the kernel struct boot_info is an
 * incomplete type that it hands back through the ports (memory_map.h, block.h,
 * arch_init.h). */

#include <stddef.h>
#include <stdint.h>

#define BOOT_MAGIC 0x324F5845u /* "EXO2": boot_info includes boot volume identity */

enum e820_type {
    E820_USABLE       = 1,
    E820_RESERVED     = 2,
    E820_ACPI_RECLAIM = 3,
    E820_ACPI_NVS     = 4,
    E820_BAD_MEMORY   = 5,
};

struct __attribute__((packed)) e820_entry {
    uint64_t base;
    uint64_t len;
    uint32_t type;
    uint32_t acpi;
};

struct __attribute__((packed)) boot_info {
    uint32_t magic;
    uint32_t mmap_count;
    uint64_t kernel_phys;
    uint64_t kernel_size;
    struct e820_entry mmap[64];
    uint8_t boot_volume_id[16];
    uint8_t boot_fs_header[16];
};

_Static_assert(offsetof(struct boot_info, boot_volume_id) == 1560, "boot volume ID offset");
_Static_assert(offsetof(struct boot_info, boot_fs_header) == 1576, "boot filesystem header offset");

#endif /* !_ARCH_X86_COMMON_BOOT_INFO_H_ */
