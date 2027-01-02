#ifndef _ARCH_ARM64_USER_ABI_ARCH_H_
#define _ARCH_ARM64_USER_ABI_ARCH_H_

/* The 64-bit ARM half of ports/outbound/user_abi.h. */

/* User programs have the gigabyte below 2 GiB, where the shared address map lies, as on
 * the other machines. A task's half of the address space is far larger; nothing is put
 * in the rest of it. */
#define ARCH_USER_VADDR_MAX 0x80000000ULL
/* EM_AARCH64 */
#define ARCH_ELF_MACHINE    183
/* ELFCLASS64 */
#define ARCH_ELF_CLASS      2

#endif /* !_ARCH_ARM64_USER_ABI_ARCH_H_ */
