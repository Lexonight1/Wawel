#ifndef _ARCH_X86_64_USER_ABI_ARCH_H_
#define _ARCH_X86_64_USER_ABI_ARCH_H_

/* The x86_64 half of ports/outbound/user_abi.h. */

/* The top of the lower half of the 48-bit address space; the upper half is the kernel's. */
#define ARCH_USER_VADDR_MAX 0x0000800000000000ULL
/* EM_X86_64 */
#define ARCH_ELF_MACHINE    62
/* ELFCLASS64 */
#define ARCH_ELF_CLASS      2

#endif /* !_ARCH_X86_64_USER_ABI_ARCH_H_ */
