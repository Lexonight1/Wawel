#ifndef _ARCH_RISCV_COMMON_CSR_H_
#define _ARCH_RISCV_COMMON_CSR_H_

#include <stdint.h>

/* The control and status registers of supervisor mode (the RISC-V Instruction Set
 * Manual, Volume II: Privileged Architecture). Name the register as the assembler does:
 * csr_read(sstatus). Each is as wide as the CPU's other registers, which is what an
 * unsigned long is. */
#define csr_read(csr) ({                                             \
    unsigned long value_;                                            \
    __asm__ volatile ("csrr %0, " #csr : "=r"(value_));              \
    value_; })
#define csr_write(csr, value) \
    __asm__ volatile ("csrw " #csr ", %0" : : "r"((unsigned long)(value)))
#define csr_set(csr, bits) \
    __asm__ volatile ("csrs " #csr ", %0" : : "r"((unsigned long)(bits)))
#define csr_clear(csr, bits) \
    __asm__ volatile ("csrc " #csr ", %0" : : "r"((unsigned long)(bits)))
/* Clear the bits and return the register as it was before. */
#define csr_read_clear(csr, bits) ({                                 \
    unsigned long value_;                                            \
    __asm__ volatile ("csrrc %0, " #csr ", %1" : "=r"(value_) : "r"((unsigned long)(bits))); \
    value_; })

#define SSTATUS_SIE  (1UL << 1)   /* interrupts enabled in supervisor mode */
#define SSTATUS_SPIE (1UL << 5)   /* what SIE becomes on return from the trap */
#define SSTATUS_SPP  (1UL << 8)   /* the trap came from supervisor mode */
#define SSTATUS_VS   (3UL << 9)   /* the vector registers: 0 is off, and their instructions illegal */
#define SSTATUS_FS   (3UL << 13)  /* the floating-point registers, likewise (3: on, and written to) */
#define SSTATUS_SUM  (1UL << 18)  /* supervisor may touch user pages */

#define SIE_SOFTWARE (1UL << 1)   /* sie and sip: the supervisor software interrupt, one CPU to another */
#define SIE_TIMER    (1UL << 5)   /* sie: the supervisor timer interrupt */
#define SIE_EXTERNAL (1UL << 9)   /* sie: a device's interrupt, through the interrupt controller */

#define SCAUSE_INTERRUPT        (~(~0UL >> 1)) /* the top bit */
#define SCAUSE_SOFTWARE         1UL /* with SCAUSE_INTERRUPT: another CPU asked for this one */
#define SCAUSE_TIMER            5UL /* with SCAUSE_INTERRUPT: the supervisor timer */
#define SCAUSE_EXTERNAL         9UL /* with SCAUSE_INTERRUPT: a device, through the interrupt controller */
#define SCAUSE_ILLEGAL          2UL
#define SCAUSE_BREAKPOINT       3UL
#define SCAUSE_USER_ECALL       8UL
#define SCAUSE_SUPERVISOR_ECALL 9UL

#define SCOUNTEREN_TIME (1UL << 1) /* user mode may read the time CSR */

#endif /* !_ARCH_RISCV_COMMON_CSR_H_ */
