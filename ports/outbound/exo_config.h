#ifndef _EXO_CONFIG_H_
#define _EXO_CONFIG_H_

#include <stdint.h>

/* Ring-3 virtual address map: where each program's fixed regions sit. Programs are
 * linked at USER_CODE_BASE (the kernel's linker script, adapters/user/user.ld). The map is the same on
 * every architecture, and every one uses 4 KiB pages. */
#define ARCH_PAGE_SIZE         4096
#define USER_CODE_BASE         0x40000000ULL
#define USER_STACK_VADDR       0x50000000ULL /* the top page of a stack, which every task starts with */
#define USER_STACK_MAX_PAGES   256           /* with what a program adds below (exo_stack_grow()) */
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
/* The filesystem's first area: its superblock and tables, and all of a filesystem of an
 * older format. Its place is fixed: boot loaders and older disks count on it. The rest of
 * the kernel follows it, 960 sectors at most. */
#define EXOFS_BASE_LBA         137
#define EXOFS_SECTORS          256
#define EXOFS_END_LBA          (EXOFS_BASE_LBA + EXOFS_SECTORS)
/* The shell, as init reads it: behind the longest kernel there can be. */
#define SHELL_DISK_LBA         1408
#define SHELL_DISK_SECTORS     640
#define SHELL_MAX_BYTES        (SHELL_DISK_SECTORS * SECTOR_SIZE)
/* The filesystem's second area: the files' bytes, in blocks of a page. 16 MiB. */
#define EXOFS_DATA_LBA         2048
#define EXOFS_BLOCK_SECTORS    8
#define EXOFS_BLOCKS           4096
#define EXOFS_DATA_END_LBA     (EXOFS_DATA_LBA + EXOFS_BLOCKS * EXOFS_BLOCK_SECTORS)
#define DISK_MAX_SECTORS_PER_IO 64

#define EXOFS_MAX_FILES        64
#define EXOFS_OLD_MAX_FILES    15   /* in the formats that are only read (EXOFS1 to EXOFS003) */
#define EXOFS_MAX_SHARDS       8
#define EXOFS_MAX_NAME         20
#define SYS_IO_MAX_BYTES       512
#define IPC_MAX_TEXT           256
/* Interrupt lines the kernel keeps books for (a count and a doorbell each): more than any
 * machine's controller numbers them, a PC's 16, a PLIC's 1,023 sources, a GIC's 1,020. */
#define EXO_IRQ_LINES          1024
#define NS_MAX_NAME            20
#define NS_MAX_ENTRIES         16

/* What a spawner gives a task it starts, out of its own: room in the capability table
 * for what the task is handed and makes, beyond what the kernel made for it, and tasks
 * it may spawn in its turn (core/sched/sched.h). The kernel only counts; these numbers
 * are the first task's and the shell's policy, from what each kind of task was measured
 * to hold. */
#define EXO_BUILTIN_CAPS          32   /* a driver, or the console task */
/* A driver of a device whose queue the kernel keeps: every buffer the device holds is
 * pinned on the driver's count, and a keyboard's holds one for each of 64 events. */
#define EXO_QUEUE_DRIVER_CAPS     96
#define EXO_INIT_KEEPS_CAPS       8    /* what the first task keeps when it starts the shell */
/* How often the first task starts a driver again that has ended, all drivers together:
 * it keeps that many time slices back when it hands the rest on, since a task without
 * one never runs and the right to take slices is the shell's from then on. */
#define EXO_DRIVER_RESTARTS       3
/* A driver that ends sooner than this after it was started is not started again: it
 * would end the same way. */
#define EXO_DRIVER_SETTLE_MS      2000U
#define EXO_NS_CAPS               16   /* the name server: a request's frame at a time */
/* A filesystem worker: the 28 buffers and the ring it shares with the router, its
 * completion queue, a pin for each request the disk holds, its own scratch frames. */
#define EXO_FS_WORKER_CAPS        80
/* The router, and more for each worker it serves: that worker's ring, buffers and
 * doorbells, and a frame for each request a client has with it. */
#define EXO_FS_ROUTER_CAPS        40
#define EXO_FS_ROUTER_SHARD_CAPS  60
#define EXO_PROGRAM_CAPS          64   /* a program the shell runs */
#define EXO_PROGRAM_TASKS         4    /* at most: half of what the shell has left, if that is less */

#endif /* !_EXO_CONFIG_H_ */

