#ifndef _ARCH_AARCH64_USER_ACCESS_ARCH_H_
#define _ARCH_AARCH64_USER_ACCESS_ARCH_H_

#include <stdbool.h>

/* The aarch64 half of ports/outbound/user_access.h, inline because it brackets every
 * copy between the kernel and a user program.
 *
 * With PSTATE.PAN set, the kernel's read or write of a page a task can reach is a fault.
 * The window clears the bit and sets it again. PAN came with ARMv8.1: a CPU without it
 * has no such protection and the window does nothing there, as on a PC without SMAP
 * (cortex-a57 and cortex-a72 have none; QEMU's "max", which the tests use, has it and
 * enforces it). The two instructions are written by their encoding, "msr pan, #0" and
 * "msr pan, #1", so that the kernel needs no assembler setting later than ARMv8.0 and
 * the compiler is never told it may use what an older CPU lacks.
 *
 * always_inline and the "memory" clobber for the reasons the other machines' files
 * give: the window must stay around the access. */
extern bool aarch64_pan;

static inline __attribute__((always_inline)) void arch_user_access_begin(void) {
    if (aarch64_pan) __asm__ volatile (".inst 0xd500409f" : : : "memory");
}

static inline __attribute__((always_inline)) void arch_user_access_end(void) {
    if (aarch64_pan) __asm__ volatile (".inst 0xd500419f" : : : "memory");
}

#endif /* !_ARCH_AARCH64_USER_ACCESS_ARCH_H_ */
