/* Host test of what the first task decides when a driver it started has ended
 * (adapters/user/drivers/driver_supervise.h): start it again, or leave it. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../adapters/user/drivers/driver_supervise.h"

#define SETTLE 200U                        /* ticks: two seconds on a clock of a hundred a second */
#define ENDED(bit) ((uint64_t)1 << (32 + (bit)))  /* a task that could ring that doorbell is gone */
#define RANG(bit)  ((uint64_t)1 << (bit))         /* the doorbell was rung, or its holder ended */

static struct supervised driver;

static void running(uint32_t bit, uint64_t since) {
    memset(&driver, 0xFF, sizeof(driver));
    driver.bit = bit;
    supervise_started(&driver, since);
    assert(driver.life == DRIVER_RUNNING && driver.started_at == since && driver.bit == bit);
}

int main(void) {
    /* Nothing ended: nothing to do, whatever else woke the supervisor. */
    running(3, 1000);
    assert(supervise_event(&driver, 0, 5000, SETTLE, 3) == SUPERVISE_NOTHING);
    assert(supervise_event(&driver, RANG(3), 5000, SETTLE, 3) == SUPERVISE_NOTHING);       /* rung, not ended */
    assert(supervise_event(&driver, ENDED(2) | ENDED(4) | RANG(2), 5000, SETTLE, 3) == SUPERVISE_NOTHING);
    assert(supervise_event(&driver, ENDED(3) >> 32 << 35, 5000, SETTLE, 3) == SUPERVISE_NOTHING); /* another's bit */
    assert(driver.life == DRIVER_RUNNING && driver.started_at == 1000);

    /* It ended after it had run for a while, and there is time to give it: again. The
     * kernel sets the doorbell's lower bit as well when its holder ends. */
    assert(supervise_event(&driver, ENDED(3) | RANG(3), 5000, SETTLE, 3) == SUPERVISE_START_AGAIN);
    /* Until the supervisor says it has started it, it is not running: the same news a
     * second time starts nothing twice. */
    assert(driver.life != DRIVER_RUNNING);
    assert(supervise_event(&driver, ENDED(3), 5000, SETTLE, 3) == SUPERVISE_NOTHING);
    supervise_started(&driver, 5001);
    assert(driver.life == DRIVER_RUNNING && driver.started_at == 5001);

    /* Every doorbell a task has, the first and the last. */
    for (uint32_t bit = 0; bit < 32; bit++) {
        running(bit, 0);
        for (uint32_t other = 0; other < 32; other++)
            if (other != bit) assert(supervise_event(&driver, ENDED(other) | RANG(other), 9999, SETTLE, 1) == SUPERVISE_NOTHING);
        assert(supervise_event(&driver, ENDED(bit), 9999, SETTLE, 1) == SUPERVISE_START_AGAIN);
    }
    /* A bit that is no doorbell's shifts nothing out of range. */
    running(32, 0);
    assert(supervise_event(&driver, UINT64_MAX, 9999, SETTLE, 3) == SUPERVISE_NOTHING);
    running(4000000000U, 0);
    assert(supervise_event(&driver, UINT64_MAX, 9999, SETTLE, 3) == SUPERVISE_NOTHING);

    /* Ended as soon as it was started: left, to the tick. */
    running(0, 1000);
    assert(supervise_event(&driver, ENDED(0), 1000, SETTLE, 3) == SUPERVISE_LEAVE_TOO_SOON);
    assert(driver.life == DRIVER_LEFT);
    running(0, 1000);
    assert(supervise_event(&driver, ENDED(0), 1000 + SETTLE - 1, SETTLE, 3) == SUPERVISE_LEAVE_TOO_SOON);
    running(0, 1000);
    assert(supervise_event(&driver, ENDED(0), 1000 + SETTLE, SETTLE, 3) == SUPERVISE_START_AGAIN);
    /* The time counts from its last start, not from its first. */
    supervise_started(&driver, 4000);
    assert(supervise_event(&driver, ENDED(0), 4000 + SETTLE - 1, SETTLE, 3) == SUPERVISE_LEAVE_TOO_SOON);

    /* No time slice left: left, however long it had run; with one, again. */
    running(7, 0);
    assert(supervise_event(&driver, ENDED(7), 100000, SETTLE, 0) == SUPERVISE_LEAVE_NO_TIME);
    assert(driver.life == DRIVER_LEFT);
    running(7, 0);
    assert(supervise_event(&driver, ENDED(7), 100000, SETTLE, 1) == SUPERVISE_START_AGAIN);
    /* Too soon is said before no time: it is the reason that would hold with time too. */
    running(7, 50);
    assert(supervise_event(&driver, ENDED(7), 60, SETTLE, 0) == SUPERVISE_LEAVE_TOO_SOON);

    /* A driver that was left stays left, and one that never was is nothing to act on. */
    running(1, 0);
    supervise_left(&driver);
    assert(driver.life == DRIVER_LEFT);
    assert(supervise_event(&driver, ENDED(1), 100000, SETTLE, 3) == SUPERVISE_NOTHING && driver.life == DRIVER_LEFT);
    driver.life = DRIVER_ABSENT;
    assert(supervise_event(&driver, ENDED(1), 100000, SETTLE, 3) == SUPERVISE_NOTHING && driver.life == DRIVER_ABSENT);

    puts("driver supervision tests passed");
    return 0;
}
