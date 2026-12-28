#ifndef _ARCH_AARCH64_LAYOUT_H_
#define _ARCH_AARCH64_LAYOUT_H_

/* Where things lie on this machine, for C, for assembly and for the linker script.
 *
 * RAM begins at 1 GiB, which is where this system's programs live (the shared user
 * address map, exo_config.h). So the kernel cannot run at RAM's own addresses, as it does
 * on the PC and on RISC-V: it runs in the upper half of the address space, where physical
 * address P is at AARCH64_KERNEL_OFFSET + P, and a task has the lower half to itself.
 * The two halves have a root table each (TTBR1_EL1 and TTBR0_EL1), each of 512 entries
 * of a gigabyte: 39 bits of address, three levels of table, as RISC-V's Sv39. */
#define AARCH64_KERNEL_OFFSET 0xFFFFFF8000000000
#define AARCH64_RAM_BASE      0x40000000   /* the one address of the machine a guest may rely on */
#define AARCH64_KERNEL_LOAD   0x40200000   /* 2 MiB into RAM: the device tree is at its start */
#define AARCH64_ADDRESS_BITS  39

#endif /* !_ARCH_AARCH64_LAYOUT_H_ */
