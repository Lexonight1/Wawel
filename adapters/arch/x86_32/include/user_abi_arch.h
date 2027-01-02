#ifndef _ARCH_X86_32_USER_ABI_ARCH_H_
#define _ARCH_X86_32_USER_ABI_ARCH_H_

/* The 32-bit x86 half of ports/outbound/user_abi.h. */

/* Programs have the second gigabyte of the address space; the rest is the kernel's. */
#define ARCH_USER_VADDR_MAX 0x80000000ULL
/* EM_386 */
#define ARCH_ELF_MACHINE    3
/* ELFCLASS32 */
#define ARCH_ELF_CLASS      1

#endif /* !_ARCH_X86_32_USER_ABI_ARCH_H_ */
