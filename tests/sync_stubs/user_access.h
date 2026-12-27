#ifndef _TEST_USER_ACCESS_H_
#define _TEST_USER_ACCESS_H_
/* Shadows ports/outbound/user_access.h in host tests: a process has no window to open. */
static inline void arch_user_access_begin(void) {}
static inline void arch_user_access_end(void) {}
#endif
