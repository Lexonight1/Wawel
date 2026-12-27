#ifndef _USER_SHELL_FS_INTERNAL_H_
#define _USER_SHELL_FS_INTERNAL_H_

#include "shell.h"
#include "exo_config.h"
#include "exo_fs.h"
#include "exo_ns.h"

#define EXOFS_BUF_ADDR USER_FS_BUF_VADDR

exo_task_t exofs_get_server(void);
bool map_exofs_buf(cap_id_t *caps);
void unmap_exofs_buf(cap_id_t *caps);

#endif /* !_USER_SHELL_FS_INTERNAL_H_ */
