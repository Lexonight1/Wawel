#ifndef _PORTS_OUTBOUND_SYSCALL_FRAME_H_
#define _PORTS_OUTBOUND_SYSCALL_FRAME_H_

#include <stdint.h>

/* The register frame a task was interrupted with, as the syscall layer sees it. Which
 * register carries what is the architecture's business; the syscall layer reads a
 * number and up to four arguments, and writes a result. It also writes results into
 * the saved frame of a task that is blocked, so the frame itself is the handle. */
struct trapframe;

#define ARCH_SYSCALL_ARGS 4U

static inline uint64_t arch_syscall_number(const struct trapframe *tf);
/* Argument `index`, 0 to ARCH_SYSCALL_ARGS - 1; 0 for any other index. */
static inline uint64_t arch_syscall_arg(const struct trapframe *tf, unsigned index);
/* The value the task sees the syscall return. */
static inline void arch_syscall_return(struct trapframe *tf, uint64_t value);
/* That value, read back: what the last arch_syscall_return() wrote. Before one, it is
 * whatever the register held, which on some machines is an argument. */
static inline uint64_t arch_syscall_result(const struct trapframe *tf);
/* A second, third or fourth result, for the few calls that return more than one:
 * `index` 1 to 3, anything else is ignored. One may share a register with an argument,
 * so read the arguments first. */
static inline void arch_syscall_return_extra(struct trapframe *tf, unsigned index, uint64_t value);

/* The architecture defines the five functions above, inline: every syscall runs through
 * them. The header is syscall_frame_arch.h (under adapters/arch), found on the include
 * path; it must leave struct trapframe incomplete. */
#include "syscall_frame_arch.h"

#endif /* !_PORTS_OUTBOUND_SYSCALL_FRAME_H_ */
