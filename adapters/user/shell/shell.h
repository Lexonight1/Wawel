#ifndef _USER_SHELL_H_
#define _USER_SHELL_H_

#include "user/sdk/exo_util.h"
#include "exo_config.h"

#define streq       exo_streq
#define starts_with exo_starts_with

extern volatile uint16_t *vga_buf;
extern cap_id_t inspect_cap_handle;
extern cap_id_t disk_cap_handle;
extern volatile uint16_t *vga_buf;
extern cap_id_t inspect_cap_handle;
extern cap_id_t disk_cap_handle;
extern cap_id_t time_pool_handle; /* the time slices nobody holds: one for each program started */
extern cap_id_t pending_disk_cap;
extern exo_task_t ns_tid_handle;
extern exo_task_t fs_tid_handle;
extern exo_task_t fs_router_tid_handle;
extern uint32_t fs_shard_count;
extern exo_task_t fs_worker_tids[EXOFS_MAX_SHARDS];

/* The doorbell of the display's driver task, where the display is not the adapter's own
 * memory: rung after the cells change. */
extern cap_id_t display_bell;
void vga_clear(void);
void shell_puts(const char *s);
void shell_print_uint(uint64_t val);
void shell_print_hex(uint64_t val);
cap_id_t shell_scratch_map(uint64_t vaddr, uint16_t rights);
void shell_scratch_unmap(cap_id_t cap);

void cmd_ls(void);
void cmd_cat(const char *filename);
void cmd_run(const char *filename);
/* At its prompt the shell waits for nothing in its mailbox but a disk capability a worker
 * hands back. Whatever else is there, any task may have put there, and it is dropped: a
 * mailbox keeps a slot for a reply whatever is in it, but what nobody takes out holds
 * one of the others for good. */
void shell_tidy_mailbox(void);
void cmd_bg(const char *filename);
bool shell_start_sharded_fs(void);
void cmd_touch(const char *filename);
void cmd_write(const char *args);
void cmd_rm(const char *filename);

void cmd_ps(void);
void cmd_caps(cap_id_t insp_cap);
void cmd_log(void);
#ifdef EXO_TRACE
void cmd_trace(void);
#endif
void cmd_alloc(void);
void cmd_kill(const char *arg);
void cmd_ipc(const char *args);

#endif /* !_USER_SHELL_H_ */
