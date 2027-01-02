#ifndef _ARCH_NEWCPU_SIZE_SIZE_ARCH_H_
#define _ARCH_NEWCPU_SIZE_SIZE_ARCH_H_

/* What registers of newbits bits make different in newcpu_common. Assembly includes this
 * file too. */

#define WORD (newbits / 8)   /* bytes in a register */
#error "blank: LOAD and STORE, the instructions that read and write a whole register"

#ifndef __ASSEMBLER__
#error "blank: the paging mode, as mmu.c needs it: levels, entries a table, how wide a page number is"

/* An address the kernel maps nothing at, which the EXO_KERNEL_FAULT_TEST build writes to. */
#error "blank: that address"
#define EXO_KERNEL_FAULT_TEST_ADDR 0xF0000000U
#endif

#endif /* !_ARCH_NEWCPU_SIZE_SIZE_ARCH_H_ */
