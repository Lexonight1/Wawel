#ifndef _ARCH_NEWCPU_COMMON_USER_ACCESS_ARCH_H_
#define _ARCH_NEWCPU_COMMON_USER_ACCESS_ARCH_H_

/* This CPU's half of ports/outbound/user_access.h. always_inline, and each statement with a
 * "memory" clobber: without it the compiler is free to move a load out of the window, and
 * has. A CPU that cannot keep the kernel off a task's pages has two empty functions, and
 * arch_cpu_init() says so. */
static inline __attribute__((always_inline)) void arch_user_access_begin(void) {
#error "blank: the kernel may touch user pages"
}

static inline __attribute__((always_inline)) void arch_user_access_end(void) {
#error "blank: and may not any more"
}

#endif /* !_ARCH_NEWCPU_COMMON_USER_ACCESS_ARCH_H_ */
