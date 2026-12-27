#ifndef _ARCH_RISCV64_TICK_H_
#define _ARCH_RISCV64_TICK_H_

/* The timer interrupt has just been taken: ask for the next one. */
void riscv_tick_taken(void);

#endif /* !_ARCH_RISCV64_TICK_H_ */
