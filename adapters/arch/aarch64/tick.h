#ifndef _ARCH_AARCH64_TICK_H_
#define _ARCH_AARCH64_TICK_H_

#include <stdbool.h>
#include <stdint.h>

/* Is `line` the timer's? Then the tick has been taken, and the next is asked for. */
bool aarch64_tick_taken(uint32_t line);

#endif /* !_ARCH_AARCH64_TICK_H_ */
