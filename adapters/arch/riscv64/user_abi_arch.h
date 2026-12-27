#ifndef _ARCH_RISCV64_USER_ABI_ARCH_H_
#define _ARCH_RISCV64_USER_ABI_ARCH_H_

/* The riscv64 half of ports/outbound/user_abi.h. */

/* User programs have the gigabyte below 2 GiB, where the shared address map lies. RAM
 * starts at 2 GiB on this machine, and the kernel runs there at its own addresses. */
#define ARCH_USER_VADDR_MAX 0x80000000ULL
/* EM_RISCV */
#define ARCH_ELF_MACHINE    243

#endif /* !_ARCH_RISCV64_USER_ABI_ARCH_H_ */
