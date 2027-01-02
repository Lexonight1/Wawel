#ifndef _ARCH_RISCV_64_SIZE_ARCH_H_
#define _ARCH_RISCV_64_SIZE_ARCH_H_

/* What registers of 64 bits and their paging mode, Sv39, make different in riscv_common.
 * Assembly includes this file too. */
#define WORD  8     /* bytes in a register, */
#define LOAD  ld    /* and how one is read from memory and written there */
#define STORE sd

#ifndef __ASSEMBLER__
/* Page tables (the Privileged Architecture, "Sv39: Page-Based 39-bit Virtual-Memory
 * System"). */
#define PAGING_NAME   "Sv39"
#define PT_LEVELS     3U            /* the root is the table of level 2 */
#define PT_INDEX_BITS 9U            /* 512 entries a table */
#define PT_PPN_BITS   44U           /* of a page's number, in an entry and in satp */
#define SATP_MODE     (8ULL << 60)
#define VIRT_LIMIT    (1ULL << 38)  /* the lower half: addresses whose bits 63 to 38 are zero */

/* An address the kernel maps nothing at, which the EXO_KERNEL_FAULT_TEST build writes to. */
#define EXO_KERNEL_FAULT_TEST_ADDR 0x0000003F00000000ULL
#endif

#endif /* !_ARCH_RISCV_64_SIZE_ARCH_H_ */
