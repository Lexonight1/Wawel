#ifndef _USER_SHELL_FS_INTERNAL_H_
#define _USER_SHELL_FS_INTERNAL_H_

#include "shell.h"
#include "exo_config.h"
#include "exo_fs.h"
#include "exo_ns.h"
#include "exo_file.h"

/* The piece of a file the shell read last, and where a page of a program it starts is
 * filled. */
#define FILE_PAGE_ADDR    USER_FS_BUF_VADDR
#define SPAWN_WINDOW_ADDR (USER_FS_BUF_VADDR + ARCH_PAGE_SIZE)

exo_task_t exofs_get_server(void);

#endif /* !_USER_SHELL_FS_INTERNAL_H_ */
