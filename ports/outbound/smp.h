#ifndef _PORTS_OUTBOUND_SMP_H_
#define _PORTS_OUTBOUND_SMP_H_

#include <stdint.h>
#include <stdbool.h>

#define EXO_MAX_CPUS 8

/* Why one CPU interrupts another. How each is delivered is the architecture's business. */
enum exo_ipi {
    EXO_IPI_RESCHEDULE, /* run the scheduler */
    EXO_IPI_MAILBOX,    /* a core mailbox message is waiting; EXO_MAILBOX_TEST builds only */
};

typedef struct {
    volatile uint32_t locked;
} exo_spinlock_t;

#define EXO_SPINLOCK_INIT { 0 }

/* Architecture adapter hooks (implemented in adapters/arch/<arch>/smp.c) */
void     arch_smp_init(uint64_t bsp_idle_stack_top);
uint32_t arch_cpu_id(void);
uint32_t arch_cpu_count(void);
bool     arch_cpu_online(uint32_t cpu);
void     arch_send_ipi(uint32_t target_cpu, enum exo_ipi kind);
uint64_t arch_cpu_idle_stack_top(void);
void     arch_enter_idle(uint64_t stack_top) __attribute__((noreturn));
void     arch_cpu_pause(void);
void     arch_cpu_halt(void);

/* Portable interrupt-safe spinlock helpers */
uint64_t arch_irq_save(void);
void     arch_irq_restore(uint64_t flags);

static inline void exo_spin_lock(exo_spinlock_t *lk) {
    while (__atomic_test_and_set(&lk->locked, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&lk->locked, __ATOMIC_RELAXED)) {
            arch_cpu_pause();
        }
    }
}

static inline void exo_spin_unlock(exo_spinlock_t *lk) {
    __atomic_clear(&lk->locked, __ATOMIC_RELEASE);
}

static inline uint64_t exo_spin_lock_irqsave(exo_spinlock_t *lk) {
    uint64_t flags = arch_irq_save();
    exo_spin_lock(lk);
    return flags;
}

static inline void exo_spin_unlock_irqrestore(exo_spinlock_t *lk, uint64_t flags) {
    exo_spin_unlock(lk);
    arch_irq_restore(flags);
}

#endif /* !_PORTS_OUTBOUND_SMP_H_ */
