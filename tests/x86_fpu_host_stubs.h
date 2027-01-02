/* Stands in for adapters/arch/x86_common/include/fpu_switch.h in the host test of the PC's
 * floating-point registers: a program may not touch CR0, so the switch is a variable. */
#ifndef _ARCH_X86_COMMON_FPU_SWITCH_H_
#define _ARCH_X86_COMMON_FPU_SWITCH_H_

#include <stdbool.h>

static bool fpu_is_on;

static inline void x86_fpu_on(void) { fpu_is_on = true; }
static inline void x86_fpu_off(void) { fpu_is_on = false; }

#endif
