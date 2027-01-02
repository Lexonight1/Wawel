#ifndef _ARCH_X86_64_SIZE_ARCH_H_
#define _ARCH_X86_64_SIZE_ARCH_H_

#include <stdint.h>

/* What a CPU in 64-bit mode makes different in x86_common. */

/* The floating-point registers saved and loaded whole, with 64-bit addresses in them. */
#define X86_FXSAVE  "fxsave64"
#define X86_FXRSTOR "fxrstor64"

/* Where the kernel maps an AHCI controller's registers: while it looks at one, and for as
 * long as it drives it. In the upper half, which is the kernel's. */
#define X86_AHCI_PROBE_VADDR 0xFFFF800000000000ULL
#define X86_AHCI_DMA_VADDR   0xFFFF800001000000ULL

/* Unmapped kernel-half address the EXO_KERNEL_FAULT_TEST build writes to. */
#define EXO_KERNEL_FAULT_TEST_ADDR 0xFFFF900000000000ULL

/* What this CPU finds behind GS: its own data (smp.c). The segment is one of the CPU's
 * own descriptors (gdt.c), because every trap loads it again. */
void x86_set_gs(uint32_t cpu_idx, const void *data);

#endif /* !_ARCH_X86_64_SIZE_ARCH_H_ */
