#ifndef _ADAPTERS_USER_DRIVERS_CONSOLE_TASK_H_
#define _ADAPTERS_USER_DRIVERS_CONSOLE_TASK_H_

/* The console task: entry of the built-in user-mode task that holds the keyboard and the
 * display for the shell and switches the display between the shell's console and a
 * window on the kernel's console log (console_task.c). */
void console_task(void);

#endif /* !_ADAPTERS_USER_DRIVERS_CONSOLE_TASK_H_ */
