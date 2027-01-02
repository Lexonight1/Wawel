#ifndef _ARCH_RISCV_COMMON_CSR_H_
#define _ARCH_RISCV_COMMON_CSR_H_

#include <stdint.h>

/* The control and status registers of supervisor mode (the RISC-V Instruction Set
 * Manual, Volume II: Privileged Architecture). Name the register as the assembler does:
 * csr_read(sstatus). */
#define csr_read(csr) ({                                             \
    uint64_t value_;                                                 \
    __asm__ volatile ("csrr %0, " #csr : "=r"(value_));              \
    value_; })
#define csr_write(csr, value) \
    __asm__ volatile ("csrw " #csr ", %0" : : "r"((uint64_t)(value)))
#define csr_set(csr, bits) \
    __asm__ volatile ("csrs " #csr ", %0" : : "r"((uint64_t)(bits)))
#define csr_clear(csr, bits) \
    __asm__ volatile ("csrc " #csr ", %0" : : "r"((uint64_t)(bits)))
/* Clear the bits and return the register as it was before. */
#define csr_read_clear(csr, bits) ({                                 \
    uint64_t value_;                                                 \
    __asm__ volatile ("csrrc %0, " #csr ", %1" : "=r"(value_) : "r"((uint64_t)(bits))); \
    value_; })

/* The CPU's free-running counter (the time CSR), in ticks of the device tree's
 * /cpus/timebase-frequency. */
static inline uint64_t riscv_time(void) {
    uint64_t now;
    __asm__ volatile ("rdtime %0" : "=r"(now));
    return now;
}

#define SSTATUS_SIE  (1ULL << 1)   /* interrupts enabled in supervisor mode */
#define SSTATUS_SPIE (1ULL << 5)   /* what SIE becomes on return from the trap */
#define SSTATUS_SPP  (1ULL << 8)   /* the trap came from supervisor mode */
#define SSTATUS_VS   (3ULL << 9)   /* the vector registers: 0 is off, and their instructions illegal */
#define SSTATUS_FS   (3ULL << 13)  /* the floating-point registers, likewise (3: on, and written to) */
#define SSTATUS_SUM  (1ULL << 18)  /* supervisor may touch user pages */

#define SIE_SOFTWARE (1ULL << 1)   /* sie and sip: the supervisor software interrupt, one CPU to another */
#define SIE_TIMER    (1ULL << 5)   /* sie: the supervisor timer interrupt */
#define SIE_EXTERNAL (1ULL << 9)   /* sie: a device's interrupt, through the interrupt controller */

#define SCAUSE_INTERRUPT        (1ULL << 63)
#define SCAUSE_SOFTWARE         1ULL /* with SCAUSE_INTERRUPT: another CPU asked for this one */
#define SCAUSE_TIMER            5ULL /* with SCAUSE_INTERRUPT: the supervisor timer */
#define SCAUSE_EXTERNAL         9ULL /* with SCAUSE_INTERRUPT: a device, through the interrupt controller */
#define SCAUSE_ILLEGAL          2ULL
#define SCAUSE_BREAKPOINT       3ULL
#define SCAUSE_USER_ECALL       8ULL
#define SCAUSE_SUPERVISOR_ECALL 9ULL

#define SCOUNTEREN_TIME (1ULL << 1) /* user mode may read the time CSR */

#endif /* !_ARCH_RISCV_COMMON_CSR_H_ */
