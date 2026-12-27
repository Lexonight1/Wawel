#ifndef _CORE_SCHED_TASK_HOOKS_H_
#define _CORE_SCHED_TASK_HOOKS_H_

#include "cap/cap.h"

/* What the scheduler requires of the syscall layer, which keeps state per task that the
 * scheduler does not look into: mailboxes, pending I/O, IPC queues, completion queues.
 * ports/inbound implements these; the scheduler calls them when a task is switched to,
 * resumed after blocking, or torn down. */
struct task;
struct trapframe;

/* The task whose syscalls this CPU now serves; 0 while it runs no task. */
void exo_syscall_set_current_task(exo_task_t task_id);

/* The disk request a blocked task was waiting for ended with `status`: make that the
 * result its syscall returns. tf is the task's saved frame. */
void exo_syscall_io_finished(struct trapframe *tf, int status);

/* A task that blocked in a syscall is about to run again, in its own address space:
 * copy out what the finished disk read or the finished IPC left for it and set the
 * syscall's result in its saved frame. */
void exo_syscall_io_resume(struct task *task, struct trapframe *tf);
void exo_sync_ipc_complete(struct task *task, struct trapframe *tf);

/* A task slot is being emptied or a task is gone: drop what was kept for it. */
void exo_syscall_clear_mailbox(int slot);
void exo_syscall_io_cleanup(exo_task_t task);
void exo_sync_ipc_exit(struct task *task);
void exo_block_async_task_exit(exo_task_t task);
void exo_notification_task_exit(exo_task_t task);

#endif /* !_CORE_SCHED_TASK_HOOKS_H_ */
