#include "arch_init.h"
#include "inbound/first_task.h"
#include "user/drivers/init_task.h"

/* The machine boots with one task, init, which is handed the machine. Nothing here is
 * this machine's own. */
const char *arch_boot_tasks_start(void) {
    return exo_first_task_start(init_task, 0);
}
