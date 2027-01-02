#ifndef _ARCH_X86_32_SIZE_ARCH_H_
#define _ARCH_X86_32_SIZE_ARCH_H_

#include <stdint.h>

/* What a CPU in 32-bit mode makes different in x86_common. */

/* The floating-point registers saved and loaded whole: the x87's and SSE's first eight,
 * which are all a program has in this mode. */
#define X86_FXSAVE  "fxsave"
#define X86_FXRSTOR "fxrstor"

/* Where the kernel maps an AHCI controller's registers: while it looks at one, and for as
 * long as it drives it. In the third gigabyte, which is the kernel's and holds nothing
 * else (mmu.c). */
#define X86_AHCI_PROBE_VADDR 0x80000000ULL
#define X86_AHCI_DMA_VADDR   0x81000000ULL

/* An address the kernel maps nothing at, which the EXO_KERNEL_FAULT_TEST build writes to:
 * in the last page of the same gigabyte. */
#define EXO_KERNEL_FAULT_TEST_ADDR 0xBFFFF000ULL

/* What this CPU finds behind GS: its own data (smp.c). The segment is one of the CPU's
 * own descriptors (gdt.c). */
void x86_set_gs(uint32_t cpu_idx, const void *data);

#endif /* !_ARCH_X86_32_SIZE_ARCH_H_ */
