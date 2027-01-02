#ifndef _ARCH_RISCV_32_SIZE_ARCH_H_
#define _ARCH_RISCV_32_SIZE_ARCH_H_

/* What registers of 32 bits and their paging mode, Sv32, make different in riscv_common.
 * Assembly includes this file too. */
#define WORD  4     /* bytes in a register, */
#define LOAD  lw    /* and how one is read from memory and written there */
#define STORE sw

#ifndef __ASSEMBLER__
/* Page tables (the Privileged Architecture, "Sv32: Page-Based 32-bit Virtual-Memory
 * Systems"). An entry can name a page of the first 16 GiB of physical addresses; the
 * kernel, which uses RAM at its own addresses, reaches the first 4. */
#define PAGING_NAME   "Sv32"
#define PT_LEVELS     2U            /* the root is the table of level 1 */
#define PT_INDEX_BITS 10U           /* 1024 entries a table */
#define PT_PPN_BITS   22U           /* of a page's number, in an entry and in satp */
#define SATP_MODE     (1ULL << 31)
#define VIRT_LIMIT    (1ULL << 32)  /* every address a register holds */

/* An address the kernel maps nothing at, which the EXO_KERNEL_FAULT_TEST build writes to:
 * far above the end of the test machine's RAM. */
#define EXO_KERNEL_FAULT_TEST_ADDR 0xF0000000ULL
#endif

#endif /* !_ARCH_RISCV_32_SIZE_ARCH_H_ */
