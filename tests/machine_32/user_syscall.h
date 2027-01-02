/* The syscalls of a machine of 32 bits, for host tests. A host test stands in for the
 * sys_* functions it needs, so none of these is ever to be called: each ends the test. */
#ifndef _TEST_MACHINE_32_USER_SYSCALL_H_
#define _TEST_MACHINE_32_USER_SYSCALL_H_
#include <stdint.h>
static inline uint64_t exo_syscall4(uint64_t number, uint64_t arg0, uint64_t arg1, uint64_t arg2,
                                    uint64_t arg3) {
    (void)number; (void)arg0; (void)arg1; (void)arg2; (void)arg3;
    __builtin_trap();
}
static inline uint64_t exo_syscall0(uint64_t number) { return exo_syscall4(number, 0, 0, 0, 0); }
static inline uint64_t exo_syscall1(uint64_t number, uint64_t arg0) {
    return exo_syscall4(number, arg0, 0, 0, 0);
}
static inline uint64_t exo_syscall2(uint64_t number, uint64_t arg0, uint64_t arg1) {
    return exo_syscall4(number, arg0, arg1, 0, 0);
}
static inline uint64_t exo_syscall3(uint64_t number, uint64_t arg0, uint64_t arg1, uint64_t arg2) {
    return exo_syscall4(number, arg0, arg1, arg2, 0);
}
static inline uint64_t exo_syscall1_extra(uint64_t number, uint64_t arg0, uint64_t extra[3]) {
    (void)extra;
    return exo_syscall4(number, arg0, 0, 0, 0);
}
static inline uint64_t exo_arch_cycles(void) { __builtin_trap(); }
#endif /* !_TEST_MACHINE_32_USER_SYSCALL_H_ */
