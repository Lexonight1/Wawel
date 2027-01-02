/* Host test of ports/inbound/trap_policy.c: the timer tick and a fault taken in user mode. */
#include <assert.h>
#include <stdio.h>
#include "../ports/inbound/trap_policy.c"
#include "../core/smp/kernel_lock.c"

enum { TASK = 7, FRAME = 0x7000, OTHER_FRAME = 0x9000, CPUS = 4 };

static struct task the_task = {.id = TASK, .state = TASK_RUNNABLE};
static bool alive, disk_busy, tick_on, needs_tick[CPUS];
static unsigned disk_ticks, scheduled, killed, ipis_to[CPUS];

uint32_t arch_cpu_id(void) { return 1; }
uint32_t arch_cpu_count(void) { return CPUS; }
void arch_cpu_pause(void) {}
void arch_send_ipi(uint32_t cpu, enum exo_ipi kind) {
    assert(cpu < CPUS && kind == EXO_IPI_RESCHEDULE);
    ipis_to[cpu]++;
}
void arch_tick_set(bool enabled) { tick_on = enabled; }
void block_irq_tick(void) { disk_ticks++; }
bool block_irq_busy(void) { return disk_busy; }
bool sched_tick_needed(uint32_t cpu) { return needs_tick[cpu]; }
bool sched_any_tick_needed(void) {
    for (int cpu = 0; cpu < CPUS; cpu++) if (needs_tick[cpu]) return true;
    return false;
}
void sched_cpu_resumed(void) {}
static unsigned ticks_begun, ticks_begun_before_scheduling;
void sched_tick_begin(void) { ticks_begun++; }
static unsigned stranded_looked_for;
void sched_report_stranded(void) { stranded_looked_for++; }
uint64_t sched_schedule(uint64_t frame) {
    assert(frame == FRAME);
    scheduled++;
    ticks_begun_before_scheduling = ticks_begun;
    return OTHER_FRAME;
}
static bool first_use;
static unsigned first_uses;
bool sched_fpu_start(struct trapframe *tf) {
    assert(tf == (struct trapframe *)FRAME);
    first_uses++;
    return first_use;
}
uint64_t sched_kill_current(const char *reason) { (void)reason; killed++; return OTHER_FRAME; }
struct task *sched_get_task(exo_task_t id) { return alive && id == TASK ? &the_task : 0; }
exo_task_t exo_syscall_current_task(void) { return TASK; }
void kprint(const char *text) { (void)text; }
void kprint_hex(uint64_t value) { (void)value; }

static void tick(void) {
    disk_ticks = scheduled = 0;
    for (int cpu = 0; cpu < CPUS; cpu++) ipis_to[cpu] = 0;
    tick_on = true;
    assert(exo_timer_tick(FRAME) == OTHER_FRAME && disk_ticks == 1 && scheduled == 1);
}

int main(void) {
    /* Tasks on CPUs 1 (this one) and 3: only CPU 3 is interrupted, and the tick stays on. */
    needs_tick[1] = needs_tick[3] = true;
    tick();
    assert(ipis_to[0] == 0 && ipis_to[1] == 0 && ipis_to[2] == 0 && ipis_to[3] == 1 && tick_on);
    assert(stranded_looked_for == 0);
    /* The scheduler is told of the tick before this CPU's own turn is ended by it. */
    assert(ticks_begun == 1 && ticks_begun_before_scheduling == 1);

    /* Nothing to run and no disk request in flight: the tick is paused, and a task left
     * without a time slice is looked for, because nothing will show it afterwards. */
    needs_tick[1] = needs_tick[3] = false;
    tick();
    assert(ipis_to[0] + ipis_to[1] + ipis_to[2] + ipis_to[3] == 0 && !tick_on);
    assert(stranded_looked_for == 1);

    /* Nothing to run but a disk request is being timed: the tick stays on. */
    disk_busy = true;
    tick();
    assert(tick_on && stranded_looked_for == 1);
    disk_busy = false;

    /* A CPU exception in user mode ends the task; one already killed from another CPU
     * is only descheduled. */
    const struct exo_fault fault = {.number = 14, .name = "page fault", .code = 6,
                                    .pc = 0x40001000, .address = 0x10, .has_address = true};
    alive = true;
    scheduled = killed = 0;
    assert(exo_user_fault((struct trapframe *)FRAME, &fault) == OTHER_FRAME);
    assert(killed == 1 && scheduled == 0);
    alive = false;
    assert(exo_user_fault((struct trapframe *)FRAME, &fault) == OTHER_FRAME);
    assert(killed == 1 && scheduled == 1);

    /* A floating-point instruction with the registers off: the task has them now and
     * tries again. If they were not what it lacked, it is a fault like any other. */
    alive = first_use = true;
    scheduled = killed = 0;
    assert(exo_fpu_first_use((struct trapframe *)FRAME, &fault) == FRAME);
    assert(first_uses == 1 && !killed && !scheduled);
    first_use = false;
    assert(exo_fpu_first_use((struct trapframe *)FRAME, &fault) == OTHER_FRAME);
    assert(first_uses == 2 && killed == 1);

    puts("trap policy tests passed");
    return 0;
}
