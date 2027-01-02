#include "arch_init.h"
#include "inbound/first_task.h"
#include "user/drivers/init_task.h"

/* The built-in image is linked to run at the start of user addresses, and the kernel, on
 * some machines, in the upper half of the address space: farther apart than the instructions reach with
 * which the compiler takes the address of something nearby. So the first task's entry
 * is read from a word of data, which can hold any address; volatile keeps the compiler
 * from putting the instructions back. */
static void (*const volatile first_entry)(void) = init_task;

/* The machine boots with one task, init, which is handed the machine. */
const char *arch_boot_tasks_start(void) {
    return exo_first_task_start(first_entry, 0);
}
