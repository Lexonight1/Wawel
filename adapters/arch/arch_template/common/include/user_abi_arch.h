#ifndef _ARCH_NEWCPU_COMMON_USER_ABI_ARCH_H_
#define _ARCH_NEWCPU_COMMON_USER_ABI_ARCH_H_

/* This CPU's half of ports/outbound/user_abi.h. */

/* User programs have the gigabyte from USER_CODE_BASE on, as on every machine. */
#define ARCH_USER_VADDR_MAX 0x80000000ULL
#error "blank: this CPU's EM_ number (the ELF specification, e_machine)"
#define ARCH_ELF_MACHINE    0
/* ELFCLASS32 or ELFCLASS64, as the registers are */
#define ARCH_ELF_CLASS      (__SIZEOF_POINTER__ / 4)

#endif /* !_ARCH_NEWCPU_COMMON_USER_ABI_ARCH_H_ */
