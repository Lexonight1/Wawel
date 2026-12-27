#ifndef _CORE_SCHED_IPC_MESSAGE_H_
#define _CORE_SCHED_IPC_MESSAGE_H_

#include <stdint.h>
#include "cap/cap.h"

#define EXO_IPC_DATA_SIZE 64

/* One synchronous IPC message. The kernel fills in the sender, its identity and the
 * reply capability; a blocked task carries its message in struct task. */
struct exo_ipc_message {
    exo_task_t sender;
    cap_id_t reply;
    uint64_t uid;
    uint64_t gid;
    uint8_t data[EXO_IPC_DATA_SIZE];
};

#endif /* !_CORE_SCHED_IPC_MESSAGE_H_ */
