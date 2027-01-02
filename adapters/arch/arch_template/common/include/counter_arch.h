#ifndef _ARCH_NEWCPU_COMMON_COUNTER_ARCH_H_
#define _ARCH_NEWCPU_COMMON_COUNTER_ARCH_H_

/* This CPU's half of machine_counter.h: a counter that every CPU of the machine reads the
 * same, that runs at a fixed rate and with interrupts off, and that a task may read. */
static inline uint64_t machine_counter(void) {
#error "blank: on a CPU of 32 bits the halves, and again if the high one moved"
    return 0;
}

#endif /* !_ARCH_NEWCPU_COMMON_COUNTER_ARCH_H_ */
