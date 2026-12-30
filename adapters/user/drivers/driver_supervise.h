#ifndef _ADAPTERS_USER_DRIVERS_DRIVER_SUPERVISE_H_
#define _ADAPTERS_USER_DRIVERS_DRIVER_SUPERVISE_H_

#include <stdbool.h>
#include <stdint.h>

/* What the first task (init_task.c) decides when a driver it started has ended: whether
 * to start it again. The rest of a restart is init's to do; this is only the decision,
 * so that it can be tried on its own.
 *
 * How init learns of the end. It makes a doorbell for each driver and hands the driver a
 * capability to ring it. The driver never rings it. The kernel tells a task whose
 * doorbell could be rung by a task that is gone: that doorbell's bit is set in the upper
 * half of what sys_mailbox_take_doorbells() returns. A driver that ends in order, because
 * the task it worked for is gone, gives the capability back first, and so is not
 * mistaken for one that died.
 *
 * The rules, after MINIX 3's reincarnation server (reference/driver-restart.md), which
 * waits longer before each restart so that a driver that keeps failing does not take the
 * machine with it. Nothing here can wait without a CPU, so the same is done by the
 * clock and a count:
 *
 *   a driver that ends sooner than `settle` after its start is left: it would end the
 *   same way again (a device that is not the one its driver drives, a device that is
 *   broken);
 *   a restart needs a time slice, and init kept only so many: with none left the driver
 *   is left. */

enum driver_life {
    DRIVER_ABSENT,   /* the machine has no such device, or nothing was started for it */
    DRIVER_RUNNING,
    DRIVER_LEFT,     /* ended, and not to be started again */
};

struct supervised {
    enum driver_life life;
    uint32_t bit;        /* which of the supervisor's doorbells the driver holds */
    uint64_t started_at; /* the tick it was last started at */
};

enum supervise_action {
    SUPERVISE_NOTHING,          /* it has not ended, or its end is nothing to act on */
    SUPERVISE_START_AGAIN,      /* then say so with supervise_started(), or supervise_left() */
    SUPERVISE_LEAVE_TOO_SOON,   /* it ended as soon as it was started */
    SUPERVISE_LEAVE_NO_TIME,    /* no time slice is left to start it with */
};

static inline void supervise_started(struct supervised *driver, uint64_t now) {
    driver->life = DRIVER_RUNNING;
    driver->started_at = now;
}

static inline void supervise_left(struct supervised *driver) {
    driver->life = DRIVER_LEFT;
}

/* `reasons` is what sys_mailbox_take_doorbells() returned, `now` the clock's tick,
 * `settle` how many ticks a driver must have run to be worth starting again, and
 * `slices_left` how many time slices the supervisor still has for restarts. */
static inline enum supervise_action supervise_event(struct supervised *driver, uint64_t reasons, uint64_t now,
                                                    uint64_t settle, uint32_t slices_left) {
    if (driver->life != DRIVER_RUNNING || driver->bit >= 32) return SUPERVISE_NOTHING;
    if (!((reasons >> 32) & (1ULL << driver->bit))) return SUPERVISE_NOTHING;
    driver->life = DRIVER_LEFT;
    if (now - driver->started_at < settle) return SUPERVISE_LEAVE_TOO_SOON;
    if (slices_left == 0) return SUPERVISE_LEAVE_NO_TIME;
    return SUPERVISE_START_AGAIN;
}

#endif /* !_ADAPTERS_USER_DRIVERS_DRIVER_SUPERVISE_H_ */
