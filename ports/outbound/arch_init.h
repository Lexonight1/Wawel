#ifndef _PORTS_OUTBOUND_ARCH_INIT_H_
#define _PORTS_OUTBOUND_ARCH_INIT_H_

#include <stdint.h>

/* What the boot path hands to kmain(): the architecture's own structure. Shared code
 * passes the pointer back to the architecture and never looks inside. */
struct boot_info;

/* What the architecture sets up at boot, in the order kmain() calls it. The console
 * (console.h) comes before all of these and the clock (clock.h) after the first. */

/* Identify the boot CPU, print what it is, and turn on its memory protections. */
void arch_cpu_init(void);
/* Find the storage controllers and register every disk that could be the boot disk
 * with the block layer (block_candidate_add() in block.h), marking the set incomplete
 * if some controller could not be inspected. */
void arch_storage_discover(const struct boot_info *info);
/* Install trap and interrupt handling on the boot CPU. Traps taken in user mode arrive
 * on the stack that ends at kstack_top until the scheduler sets a task's own. */
void arch_traps_init(uint64_t kstack_top);
/* Start the periodic tick at `hz` interrupts a second (see arch_tick_set() in clock.h). */
void arch_tick_init(uint32_t hz);
/* Create the tasks this machine boots with (its built-in drivers and the task that loads
 * the shell from the boot disk) and give each the capabilities for its devices, minted
 * here. Called once, when the scheduler, the capability table and the block layer are
 * ready and no task has run yet. A test build may start a device self-test here too.
 * Returns 0, or the message the boot stops with. */
const char *arch_boot_tasks_start(void);

#endif /* !_PORTS_OUTBOUND_ARCH_INIT_H_ */
