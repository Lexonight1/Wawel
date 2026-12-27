#include "kernel_lock.h"

exo_spinlock_t exo_kernel_lock_word = EXO_SPINLOCK_INIT;

void exo_kernel_lock_forever(void) {
    for (;;) {
        (void)__atomic_test_and_set(&exo_kernel_lock_word.locked, __ATOMIC_ACQUIRE);
        arch_cpu_pause();
    }
}
