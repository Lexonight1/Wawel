#include "exo_fs.h"
#include "exo_ns.h"
#include "bench_common.h"

#define PROBE_CPU 3U
#define WARMUP_CALLS 100U

__attribute__((section(".text.entry"), noreturn, no_stack_protector))
void _start(void) {
    exo_user_init_canary();
    cap_id_t boot;
    while ((boot = sys_cap_recv()) == EXO_INVALID_CAP) sys_yield();
    if (sys_cap_bind(boot, USER_SCRATCH_VADDR, CAP_RIGHT_READ) != 0) sys_exit(1);
    exo_task_t ns = *(const exo_task_t *)USER_SCRATCH_VADDR;
    sys_cap_revoke(boot);
    if (exo_ns_register(ns, USER_SCRATCH_VADDR, "bench-probe", sys_getpid()) != 0) sys_exit(1);

    cap_id_t frame;
    while ((frame = sys_cap_recv()) == EXO_INVALID_CAP) sys_yield();
    if (sys_cap_bind(frame, USER_WORKER_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) sys_exit(1);
    struct bench_ctl *ctl = (struct bench_ctl *)USER_WORKER_VADDR;

    if (!exo_bench_pin(PROBE_CPU, true)) {
        sys_print("[BENCH] ERROR: probe could not be pinned\n");
        sys_exit(1);
    }
    for (uint32_t calls = 0; calls < WARMUP_CALLS; calls++) sys_getpid();
    __atomic_store_n(&ctl->ready, 1, __ATOMIC_RELEASE);

    while (!__atomic_load_n(&ctl->stop, __ATOMIC_ACQUIRE)) {
        uint32_t phase = __atomic_load_n(&ctl->phase, __ATOMIC_ACQUIRE);
        if (phase == 0 || phase >= BENCH_PHASES) continue;
        uint64_t phase_start = exo_arch_cycles();
        __atomic_store_n(&ctl->started_phase, phase, __ATOMIC_RELEASE);
        while (__atomic_load_n(&ctl->phase, __ATOMIC_ACQUIRE) == phase) {
            uint64_t begin = exo_arch_cycles();
            sys_getpid();
            uint64_t cycles = exo_arch_cycles() - begin;
            if (phase != __atomic_load_n(&ctl->phase, __ATOMIC_ACQUIRE)) break;
            if (cycles > ctl->max_cycles[phase]) ctl->max_cycles[phase] = cycles;
            ctl->samples[phase]++;
        }
        ctl->probe_tsc_cycles[phase] = exo_arch_cycles() - phase_start;
        __atomic_store_n(&ctl->completed_phase, phase, __ATOMIC_RELEASE);
    }
    sys_exit(0);
}
