#ifndef _ARCH_NEWCPU_COMMON_TIMER_H_
#define _ARCH_NEWCPU_COMMON_TIMER_H_

/* The timer interrupt has just been taken: ask for the next one. */
void newcpu_tick_taken(void);

#endif /* !_ARCH_NEWCPU_COMMON_TIMER_H_ */
