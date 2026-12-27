#ifndef _EXO_SYNC_IPC_H_
#define _EXO_SYNC_IPC_H_

#include <stdint.h>
#include <stdbool.h>
#include "cap.h"
#include "sched/ipc_message.h"
#include "sched/task_hooks.h"

#define EXO_IPC_ANY 0

#define EXO_IPC_EPERM  (-1)
#define EXO_IPC_ESRCH  (-3)
#define EXO_IPC_EIO    (-5)
#define EXO_IPC_ENOMEM (-12)
#define EXO_IPC_EFAULT (-14)
#define EXO_IPC_EINVAL (-22)
#define EXO_IPC_EPIPE  (-32)
#define EXO_IPC_EDEADLK (-35)

/* exo_sync_ipc_complete() and exo_sync_ipc_exit() are declared in sched/task_hooks.h. */
bool exo_sync_ipc_dispatch(exo_task_t caller, uint64_t space, uint64_t number,
                           struct trapframe *tf);
int exo_sync_ipc_cancel_reply(exo_task_t caller, cap_id_t reply);

#endif
