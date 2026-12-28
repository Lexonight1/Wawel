#ifndef _EXO_FIRST_TASK_H_
#define _EXO_FIRST_TASK_H_

#include <stdbool.h>
#include <stdint.h>
#include "cap/cap.h"

/* How a machine's boot code (arch_boot_tasks_start(), arch_init.h) starts the first task
 * and hands it the machine. It is the same on every machine, so it is here once; what a
 * machine adds of its own, a test build's extra task, stays in its adapter. */

/* Deposit a kernel-owned capability in dest's mailbox, then make it dest's own. A send
 * from the kernel skips the capability check, so the mint is checked here: false for a
 * capability that was not minted. */
bool exo_delegate_cap(exo_task_t dest, cap_id_t cap, uint16_t rights);

/* Create the one task the kernel starts, at `entry` in the built-in image, give it one
 * time slice to run on, and hand it four capabilities, which is what a mailbox holds: the
 * right to the machine's devices, the time slices nobody holds, the boot disk, and the
 * right to inspect tasks. `disk_resource` is what the disk's capability names (a PC's
 * ports; 0 where a disk has none). Returns 0, or the message the boot stops with. */
const char *exo_first_task_start(void (*entry)(void), uint64_t disk_resource);

#endif /* !_EXO_FIRST_TASK_H_ */
