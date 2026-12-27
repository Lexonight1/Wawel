#ifndef _LIBOS_EXO_IPC_H_
#define _LIBOS_EXO_IPC_H_

#include "user/sdk/exo_user.h"

struct exo_ipc_msg {
    cap_id_t reply_cap;
    uint64_t seq;
    char     text[256];
};

#endif /* !_LIBOS_EXO_IPC_H_ */
