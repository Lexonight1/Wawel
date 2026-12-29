#ifndef _LIBOS_SHELL_LOADER_H_
#define _LIBOS_SHELL_LOADER_H_

#include "cap/cap.h"

/* What the shell is started with. `cells` and `bell` are EXO_INVALID_CAP on a machine
 * without a display. Each is the caller's own and may be passed on. */
struct shell_start {
    cap_id_t disk;      /* the boot disk */
    cap_id_t ring;      /* the console input ring */
    cap_id_t cells;     /* the text cells the shell writes */
    cap_id_t bell;      /* the doorbell of the task that shows them */
    cap_id_t time;      /* the time slices nobody holds */
    cap_id_t inspect;   /* the right to inspect tasks */
#ifdef EXO_AHCI_STAGING_TEST
    cap_id_t no_frame;  /* memory that is no frame, for the test of the disk's own buffer */
#endif
};

/* The first task's last step, which it takes itself: read shell.elf from the boot disk
 * through SYS_DISK_READ, start it, and hand it these capabilities with all the first
 * task may still hold and spawn. It is a step of the first task and not a task of its
 * own because a task's children end with it: the shell is the child of a task that
 * stays. On a failure it says why and returns, and the machine stays as it is. */
void shell_loader_run(const struct shell_start *with);

#endif /* !_LIBOS_SHELL_LOADER_H_ */
