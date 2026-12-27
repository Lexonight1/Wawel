#ifndef _EXO_CONFIG_H_
#define _EXO_CONFIG_H_

#include <stdint.h>

/* Ring-3 virtual address map: where each program's fixed regions sit. Programs are
 * linked at USER_CODE_BASE (the kernel's linker script, adapters/user/user.ld). The map is the same on
 * every architecture, and every one uses 4 KiB pages. */
#define ARCH_PAGE_SIZE         4096
#define USER_CODE_BASE         0x40000000ULL
#define USER_STACK_VADDR       0x50000000ULL
#define USER_CONSOLE_RING_VADDR    0x60000000ULL
#define USER_LOADER_BUF_VADDR     0x61000000ULL
#define USER_FS_BUF_VADDR      0x70000000ULL
#define USER_SCRATCH_VADDR     0x71000000ULL
#define USER_WORKER_VADDR      0x72000000ULL
#define USER_IPC_VADDR         0x73000000ULL
#define USER_FS_RING_VADDR     0x74000000ULL
#define USER_FS_POOL_VADDR     0x75000000ULL
#define USER_BLOCK_CQ_VADDR    0x76000000ULL
#define USER_VGA_MMIO_VADDR    0x77000000ULL
/* The highest of these must stay below the architecture's user address limit
 * (ARCH_USER_VADDR_MAX in user_abi.h, which checks it). The map is kept inside
 * [0x40000000, 0x80000000), so it is also clear of RAM that begins at 2 GiB. */

#define SECTOR_SIZE            512
#define STAGE1_LBA             0
#define STAGE1_SECTORS         1
#define STAGE2_LBA             (STAGE1_LBA + STAGE1_SECTORS)
#define STAGE2_SECTORS         8
#define KERNEL_LBA             (STAGE2_LBA + STAGE2_SECTORS)
#define KERNEL_HEAD_SECTORS    64
#define KERNEL_MAX_SECTORS     1024
#define KERNEL_MAX_BYTES       (KERNEL_MAX_SECTORS * SECTOR_SIZE)
#define SHELL_DISK_LBA         (KERNEL_LBA + KERNEL_HEAD_SECTORS)
#define SHELL_DISK_SECTORS     64
#define SHELL_MAX_BYTES        (SHELL_DISK_SECTORS * SECTOR_SIZE)
#define EXOFS_BASE_LBA         (SHELL_DISK_LBA + SHELL_DISK_SECTORS)
#define EXOFS_SECTORS          256
#define EXOFS_END_LBA          (EXOFS_BASE_LBA + EXOFS_SECTORS)
#define DISK_MAX_SECTORS_PER_IO 64

#define EXOFS_MAX_FILES        15
#define EXOFS_MAX_SHARDS       8
#define EXOFS_MAX_NAME         20
#define EXOFS_BUF_PAGES        8
#define SYS_IO_MAX_BYTES       512
/* The largest ELF image SYS_SPAWN_ELF accepts: what the shell's load buffer holds. */
#define SPAWN_ELF_MAX_BYTES    (EXOFS_BUF_PAGES * ARCH_PAGE_SIZE)
#define IPC_MAX_TEXT           256
/* Interrupt lines the kernel keeps books for (a count and a doorbell each): more than any
 * machine's controller numbers them, a PC's 16, a PLIC's 1,023 sources, a GIC's 1,020. */
#define EXO_IRQ_LINES          1024
#define NS_MAX_NAME            20
#define NS_MAX_ENTRIES         16

#endif /* !_EXO_CONFIG_H_ */

