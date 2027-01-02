#ifndef _ARCH_ARM_COMMON_TIMER_H_
#define _ARCH_ARM_COMMON_TIMER_H_

#include <stdbool.h>
#include <stdint.h>

/* Is `line` the timer's? Then the tick has been taken, and the next is asked for. */
bool arm_tick_taken(uint32_t line);

#endif /* !_ARCH_ARM_COMMON_TIMER_H_ */
