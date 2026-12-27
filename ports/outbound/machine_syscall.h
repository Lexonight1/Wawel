#ifndef _PORTS_OUTBOUND_MACHINE_SYSCALL_H_
#define _PORTS_OUTBOUND_MACHINE_SYSCALL_H_

#include <stdbool.h>
#include <stdint.h>
#include "cap/cap.h"

struct trapframe;

/* The syscalls that exist for one machine's devices and mean nothing on another: on a PC,
 * the byte-wide I/O ports of the keyboard (SYS_PORT_IN8). exo_syscall_enter() offers
 * a syscall here when no portable dispatcher has claimed its number. Claim it, check the caller's capability, set its
 * result in the frame and return true; return false for any other number. An
 * architecture with no such syscalls returns false. */
bool arch_dispatch_machine_syscall(exo_task_t caller, uint64_t number, struct trapframe *tf);

#endif /* !_PORTS_OUTBOUND_MACHINE_SYSCALL_H_ */
