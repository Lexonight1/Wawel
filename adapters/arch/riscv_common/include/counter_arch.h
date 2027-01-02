#ifndef _ARCH_RISCV_COMMON_COUNTER_ARCH_H_
#define _ARCH_RISCV_COMMON_COUNTER_ARCH_H_

#include "time_csr.h"

/* RISC-V's half of machine_counter.h: the time CSR, which every hart reads the same. */
static inline uint64_t machine_counter(void) {
    return riscv_time();
}

#endif /* !_ARCH_RISCV_COMMON_COUNTER_ARCH_H_ */
