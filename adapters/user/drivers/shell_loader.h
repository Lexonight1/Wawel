#ifndef _LIBOS_SHELL_LOADER_H_
#define _LIBOS_SHELL_LOADER_H_

/* Built-in Ring-3 task: reads shell.elf from the boot disk through SYS_DISK_READ, starts
 * it, hands it the capabilities it was given, and exits. */
void shell_loader_task(void);

#endif /* !_LIBOS_SHELL_LOADER_H_ */
