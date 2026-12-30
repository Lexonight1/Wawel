"""Broken versions of what the first task decides when a driver it started has ended.

Run it: python3 tests/broken_versions.py tests/broken_versions/driver_supervise.py"""
TARGET = "test-driver-supervise"
F = 'adapters/user/drivers/driver_supervise.h'
RUNNING = '    if (driver->life != DRIVER_RUNNING || driver->bit >= 32) return SUPERVISE_NOTHING;'
ENDED = '    if (!((reasons >> 32) & (1ULL << driver->bit))) return SUPERVISE_NOTHING;'
SOON = '    if (now - driver->started_at < settle) return SUPERVISE_LEAVE_TOO_SOON;'
TIME = '    if (slices_left == 0) return SUPERVISE_LEAVE_NO_TIME;'
BROKEN = [
    (F, 'a driver that was left is started again', RUNNING,
     '    if (driver->life == DRIVER_ABSENT || driver->bit >= 32) return SUPERVISE_NOTHING;'),
    (F, 'a driver that never was is started', RUNNING,
     '    if (driver->life == DRIVER_LEFT || driver->bit >= 32) return SUPERVISE_NOTHING;'),
    (F, 'a bit that is no doorbell is shifted by', RUNNING,
     '    if (driver->life != DRIVER_RUNNING) return SUPERVISE_NOTHING;'),
    (F, 'the last doorbell is no doorbell', RUNNING, RUNNING.replace('>= 32', '>= 31')),
    (F, 'a doorbell that was rung is taken for a driver that ended', ENDED,
     '    if (!((reasons | reasons >> 32) & (1ULL << driver->bit))) return SUPERVISE_NOTHING;'),
    (F, 'the end of a driver is looked for among the rings', ENDED,
     '    if (!(reasons & (1ULL << driver->bit))) return SUPERVISE_NOTHING;'),
    (F, "any driver's end is this driver's", ENDED,
     '    if (!(reasons >> 32)) return SUPERVISE_NOTHING;'),
    (F, "the next doorbell's holder is taken for this driver", ENDED, ENDED.replace('1ULL << driver->bit', '2ULL << driver->bit')),
    (F, 'a driver is started again whether or not it ended', ENDED + '\n', ''),
    (F, 'the same news starts a driver twice',
     '    driver->life = DRIVER_LEFT;\n    if (now', '    if (now'),
    (F, 'a driver that ended at once is started again', SOON + '\n', ''),
    (F, 'a driver that had run exactly long enough is left', SOON, SOON.replace('< settle', '<= settle')),
    (F, 'a driver one tick short of long enough is started again', SOON, SOON.replace('< settle', '+ 1 < settle')),
    (F, 'the time is counted from the first tick of the clock', SOON, SOON.replace('now - driver->started_at', 'now')),
    (F, 'a start is not remembered',
     '    driver->life = DRIVER_RUNNING;\n    driver->started_at = now;', '    driver->life = DRIVER_RUNNING;'),
    (F, 'a driver that is started is not running',
     '    driver->life = DRIVER_RUNNING;\n    driver->started_at = now;', '    driver->started_at = now;'),
    (F, 'a driver is started with no time slice to give it', TIME + '\n', ''),
    (F, 'the last time slice is not used', TIME, TIME.replace('== 0', '<= 1')),
    (F, 'no time is said where too soon is the reason',
     SOON + '\n' + TIME, TIME + '\n' + SOON),
    (F, 'too soon is said where no time is the reason', TIME, TIME.replace('SUPERVISE_LEAVE_NO_TIME', 'SUPERVISE_LEAVE_TOO_SOON')),
    (F, 'a driver that is left is not left',
     'static inline void supervise_left(struct supervised *driver) {\n    driver->life = DRIVER_LEFT;',
     'static inline void supervise_left(struct supervised *driver) {\n    (void)driver;'),
]
