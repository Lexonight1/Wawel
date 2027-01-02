#ifndef _ARCH_X86_COMMON_PC_DEVICES_H_
#define _ARCH_X86_COMMON_PC_DEVICES_H_

/* The PC devices that capabilities name: the resource of the capability minted for each
 * at boot (boot_tasks.c) and checked when a task uses it (machine_syscall.c). */
#define PC_KBD_IRQ_LINE       1          /* CAP_IRQ: the PS/2 keyboard */
#define PC_KBD_DATA_PORT      0x60
#define PC_KBD_STATUS_PORT    0x64
#define PC_VGA_TEXT_BUFFER    0xB8000ULL /* CAP_MMIO: the VGA text buffer */
#define PC_ATA_PRIMARY_PORTS  0x1F0ULL   /* CAP_DISK: names the disk; the block layer does the I/O */

#endif /* !_ARCH_X86_COMMON_PC_DEVICES_H_ */
