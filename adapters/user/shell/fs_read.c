#include "fs_internal.h"

#define SERVICE_READY_TIMEOUT_MS 5000U

static int shell_check_task_alive(exo_task_t tid);
static bool router_stopped;
static bool fs_bootstrapping;
static uint32_t starting_shard;

/* The disk capability a worker handed back has been taken out of the mailbox. */
static void disk_came_back(void) {
    disk_cap_handle  = pending_disk_cap;
    pending_disk_cap = EXO_INVALID_CAP;
    fs_tid_handle    = 0;
    shell_puts("[shell] Reclaimed late-returned CAP_DISK capability.\n");
}

static void shell_reclaim_pending_disk(void) {
    if (pending_disk_cap != EXO_INVALID_CAP && sys_cap_recv_id(pending_disk_cap) == pending_disk_cap)
        disk_came_back();
}

void shell_tidy_mailbox(void) {
    cap_id_t cap;
    while ((cap = sys_cap_recv()) != EXO_INVALID_CAP) {
        if (cap == pending_disk_cap) disk_came_back();
        else sys_cap_revoke(cap);   /* its own if it was handed over; nothing if only named */
    }
}

exo_task_t exofs_get_server(void) {
    shell_reclaim_pending_disk();
    if (ns_tid_handle == 0) return 0;
    if (fs_router_tid_handle != 0) {
        if (shell_check_task_alive(fs_router_tid_handle) != 0) return fs_router_tid_handle;
        shell_puts(fs_shard_count > 1
            ? "ERROR: Filesystem router stopped; sharded filesystem unavailable.\n"
            : "WARNING: Filesystem router stopped; using fs_server directly. Reboot before retrying router.\n");
        router_stopped = true;
        fs_router_tid_handle = 0;
    }
    if (fs_shard_count > 1 && router_stopped) return 0;
    return exo_ns_lookup(ns_tid_handle, USER_SCRATCH_VADDR, "exofs");
}

/* Read the directory straight from the disk, which the shell can do only while it still
 * holds the disk capability. The result lives in one static copy that the next call
 * overwrites: a directory is larger than the stack. NULL if it cannot be read. */
static const struct exofs_directory *exofs_read_dir_local(void) {
    static struct exofs_directory directory;
    static _Alignas(ARCH_PAGE_SIZE) uint8_t table[EXOFS_TABLE_MAX_BYTES];
    return disk_cap_handle != EXO_INVALID_CAP && exofs_load_directory(disk_cap_handle, table, &directory)
           ? &directory : NULL;
}

static const struct exofs_entry *exofs_find_local(const struct exofs_directory *sb, const char *name) {
    for (uint32_t i = 0; i < sb->file_count; i++)
        if (streq(sb->entries[i].name, name)) return &sb->entries[i];
    return NULL;
}

/* A file read straight from the disk, a page at a time: a page of a file is a block of it,
 * and lies in one piece in every format. */
struct local_file {
    const struct exofs_directory *directory;
    const struct exofs_entry     *entry;
    struct exo_sectors            page;
    uint32_t                      number; /* of the page that `page` is */
};

static bool local_file_read(void *from, uint32_t offset, void *to, uint32_t length) {
    struct local_file *file = from;
    for (uint32_t done = 0; done < length;) {
        uint32_t at = offset + done, number = at / ARCH_PAGE_SIZE, within = at % ARCH_PAGE_SIZE;
        if (at >= file->entry->byte_size) return false;
        if (!file->page.count || file->number != number) {
            uint32_t left = (file->entry->byte_size - (at - within) + SECTOR_SIZE - 1) / SECTOR_SIZE;
            uint32_t wanted = left < EXOFS_BLOCK_SECTORS ? left : EXOFS_BLOCK_SECTORS;
            file->page.held = 0;
            file->page.count = exofs_file_run(file->directory, file->entry, at - within, wanted, &file->page.lba);
            file->number = number;
        }
        uint32_t take = length - done < ARCH_PAGE_SIZE - within ? length - done : ARCH_PAGE_SIZE - within;
        if (!exo_sectors_read(&file->page, within, (uint8_t *)to + done, take)) return false;
        done += take;
    }
    return true;
}

/* A file the shell is reading: through the filesystem service, or, while the shell is
 * starting that service and holds the disk, straight from its sectors. */
struct open_file {
    struct exo_file   served;
    struct local_file local;
    struct exo_image  image;
    cap_id_t          page;
};

static void close_file(struct open_file *file) {
    shell_scratch_unmap(file->page);
}

static bool open_file(const char *filename, struct open_file *file) {
    file->page = shell_scratch_map(FILE_PAGE_ADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE);
    if (file->page == EXO_INVALID_CAP) return false;

    exo_task_t fs_tid = fs_bootstrapping ? 0 : exofs_get_server();
    if (fs_tid != 0) {
        file->served = (struct exo_file){.fs = fs_tid, .scratch = USER_SCRATCH_VADDR, .name = filename,
                                         .page = (uint8_t *)FILE_PAGE_ADDR};
        if (exo_file_open(&file->served)) {
            file->image = exo_file_image(&file->served);
            return true;
        }
    } else {
        const struct exofs_directory *directory = exofs_read_dir_local();
        const struct exofs_entry *entry = directory ? exofs_find_local(directory, filename) : NULL;
        if (entry) {
            file->local = (struct local_file){.directory = directory, .entry = entry,
                                              .page = {.disk = disk_cap_handle, .page = (uint8_t *)FILE_PAGE_ADDR}};
            file->image = (struct exo_image){.read = local_file_read, .from = &file->local,
                                             .size = entry->byte_size};
            return true;
        }
    }
    close_file(file);
    return false;
}

void cmd_ls(void) {
    exo_task_t fs_tid = exofs_get_server();
    if (fs_tid != 0) {
        static struct exo_fs_dir_entry entries[EXOFS_MAX_FILES]; /* not for a stack of a page */
        uint32_t bytes = 0;
        if (exo_fs_rpc(fs_tid, USER_SCRATCH_VADDR, FS_OP_LS, NULL,
                       0, 0, NULL, entries, sizeof(entries), &bytes, NULL) != 0) {
            shell_puts("ERROR: IPC ls request to fs_server failed.\n");
            return;
        }
        uint32_t count = bytes / (uint32_t)sizeof(struct exo_fs_dir_entry);
        shell_puts("ExoFS Files [via fs_server IPC] (");
        shell_print_uint(count);
        shell_puts("):\n");
        for (uint32_t i = 0; i < count; i++) {
            shell_puts("  ");
            shell_puts(entries[i].name);
            shell_puts("  (");
            shell_print_uint(entries[i].byte_size);
            shell_puts(" bytes, LBA ");
            shell_print_uint(entries[i].start_lba);
            shell_puts(")\n");
        }
        return;
    }

    const struct exofs_directory *sb = exofs_read_dir_local();
    if (!sb) {
        shell_puts("ERROR: ExoFS unavailable (start 'bg ns.elf' then 'bg fs_server.elf').\n");
        return;
    }
    shell_puts("ExoFS Files [local bootstrap] (");
    shell_print_uint(sb->file_count);
    shell_puts("):\n");
    for (uint32_t i = 0; i < sb->file_count; i++) {
        shell_puts("  ");
        shell_puts(sb->entries[i].name);
        shell_puts("  (");
        shell_print_uint(sb->entries[i].byte_size);
        shell_puts(" bytes, LBA ");
        shell_print_uint(sb->entries[i].start_lba);
        shell_puts(")\n");
    }
}

void cmd_cat(const char *filename) {
    while (*filename == ' ') filename++;
    if (*filename == '\0') {
        shell_puts("Usage: cat <filename>\n");
        return;
    }

    struct open_file file;
    if (!open_file(filename, &file)) {
        shell_puts("File not found or unreadable: ");
        shell_puts(filename);
        shell_puts("\n");
        return;
    }
    char text[129];
    char last = '\n';
    for (uint32_t at = 0; at < file.image.size;) {
        uint32_t take = file.image.size - at < sizeof(text) - 1 ? file.image.size - at : sizeof(text) - 1;
        if (!file.image.read(file.image.from, at, text, take)) {
            shell_puts("\nERROR: The rest of the file cannot be read.");
            last = '\0';
            break;
        }
        /* One character at a time: a file may hold a zero, which ends a string. */
        for (uint32_t i = 0; i < take; i++) {
            char character[2] = { text[i], '\0' };
            shell_puts(character);
        }
        last = text[take - 1];
        at += take;
    }
    if (last != '\n') shell_puts("\n");
    close_file(&file);
}

static int shell_check_task_alive(exo_task_t tid) {
    return (int)sys_task_alive(tid);
}

static void abort_spawned_child(exo_task_t tid, const char *err_prefix) {
    shell_puts(err_prefix);
    if (inspect_cap_handle != EXO_INVALID_CAP && sys_kill(inspect_cap_handle, tid) == 0) {
        shell_puts(" (terminated Task ");
        shell_print_uint(tid);
        shell_puts(")\n");
    } else {
        shell_puts(" (unable to confirm termination of Task ");
        shell_print_uint(tid);
        shell_puts(")\n");
    }
}

static void spawn_from_exofs(const char *filename, bool wait_briefly) {
    while (*filename == ' ') filename++;
    if (*filename == '\0') {
        shell_puts(wait_briefly ? "Usage: run <prog.elf>\n" : "Usage: bg <prog.elf>\n");
        return;
    }

    bool is_ns_server = streq(filename, "ns.elf");
    if (is_ns_server && ns_tid_handle != 0 && shell_check_task_alive(ns_tid_handle) == 1) {
        shell_puts("ERROR: Name Service is already running (TID=");
        shell_print_uint(ns_tid_handle);
        shell_puts(").\n");
        return;
    }

    bool is_fs_server = streq(filename, "fs_server.elf");
    bool is_fs_router = streq(filename, "fs_router.elf");
    if (is_fs_router) {
        if (router_stopped) {
            shell_puts("WARNING: Using fs_server directly; reboot before retrying the router.\n");
            return;
        }
        if (fs_router_tid_handle != 0 && shell_check_task_alive(fs_router_tid_handle) == 1) {
            shell_puts("ERROR: Filesystem router is already running.\n");
            return;
        }
        if (ns_tid_handle == 0 || fs_tid_handle == 0) {
            shell_puts("ERROR: Start Name Service and fs_server before fs_router.\n");
            return;
        }
    }
    if (is_fs_server) {
        shell_reclaim_pending_disk();
        if (ns_tid_handle == 0) {
            shell_puts("ERROR: Start Name Service first ('bg ns.elf') before 'bg fs_server.elf'.\n");
            return;
        }
        if (disk_cap_handle == EXO_INVALID_CAP) {
            shell_puts(pending_disk_cap != EXO_INVALID_CAP
                ? "ERROR: CAP_DISK transfer still pending with slow fs_server.\n"
                : "ERROR: Shell no longer holds CAP_DISK (fs_server already running).\n");
            return;
        }
    }

    struct open_file file;
    if (!open_file(filename, &file)) {
        shell_puts("Program not found: ");
        shell_puts(filename);
        shell_puts("\n");
        return;
    }
    exo_task_t tid = exo_spawn(&file.image, SPAWN_WINDOW_ADDR, filename, EXO_OWN_IDENTITY, 0);
    close_file(&file);
    if (tid == 0) {
        shell_puts("ERROR: Not a program this machine runs, or no room for it!\n");
        return;
    }
    /* The policy, all of it. What a task may hold and spawn beyond its image, by what it
     * is: the servers what they were measured to need, a program the same as any other.
     * Then one time slice each, and so an equal turn. */
    uint32_t workers = fs_shard_count ? fs_shard_count : 1;
    uint32_t room = is_ns_server ? EXO_NS_CAPS :
                    is_fs_server ? EXO_FS_WORKER_CAPS :
                    is_fs_router ? EXO_FS_ROUTER_CAPS + EXO_FS_ROUTER_SHARD_CAPS * workers :
                    EXO_PROGRAM_CAPS;
    /* Tasks are the scarce thing, sixteen in all: a program may spawn half of what the
     * shell has left, EXO_PROGRAM_TASKS at most, so that the next program can still be
     * started and still spawn. A server spawns nothing. */
    uint32_t own_room = 0, own_tasks = 0;
    exo_own_allowance(&own_room, &own_tasks);
    uint32_t spawns = is_ns_server || is_fs_server || is_fs_router ? 0 :
                      own_tasks / 2 < EXO_PROGRAM_TASKS ? own_tasks / 2 : EXO_PROGRAM_TASKS;
    if (sys_allowance_give(tid, room, spawns) != 0) {
        abort_spawned_child(tid, "ERROR: No room left for the program");
        return;
    }
    if (!exo_give_time(time_pool_handle, tid)) {
        abort_spawned_child(tid, "ERROR: No time slice left for the program");
        return;
    }

    if (is_ns_server) {
        ns_tid_handle = tid;
    } else {
        if (is_fs_router) {
            for (uint32_t i = 0; i < fs_shard_count; i++) {
                exo_task_t worker = fs_shard_count > 1 ? fs_worker_tids[i] : fs_tid_handle;
                if (exo_fs_rpc(worker, USER_SCRATCH_VADDR, FS_OP_AUTHORIZE_ROUTER, NULL,
                               tid, 0, NULL, NULL, 0, NULL, NULL) != 0) {
                    abort_spawned_child(tid, "ERROR: Failed to authorize filesystem router");
                    return;
                }
            }
        }
        /* A worker started at boot gets a copy of the disk capability. The copy is the
         * shell's own until it is handed over, because the kernel delivers only what the
         * sender owns: if the worker is never given it, the shell revokes it. */
        cap_id_t worker_disk = disk_cap_handle;
        cap_id_t disk_copy = EXO_INVALID_CAP;
        if (is_fs_server && fs_bootstrapping) {
            disk_copy = sys_cap_dup(disk_cap_handle, sys_getpid(),
                                    CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT);
            if (disk_copy == EXO_INVALID_CAP) {
                abort_spawned_child(tid, "ERROR: Failed to duplicate disk capability");
                return;
            }
            worker_disk = disk_copy;
        }
        cap_id_t boot_cap = shell_scratch_map(USER_SCRATCH_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE);
        if (boot_cap == EXO_INVALID_CAP) {
            if (disk_copy != EXO_INVALID_CAP) sys_cap_revoke(disk_copy);
            abort_spawned_child(tid, "ERROR: Failed to allocate bootstrap frame");
            return;
        }
        uint64_t *boot_info = (uint64_t *)USER_SCRATCH_VADDR;
        boot_info[0] = (uint64_t)ns_tid_handle;
        boot_info[1] = (uint64_t)sys_getpid();
        boot_info[2] = is_fs_server ? (uint64_t)worker_disk : (uint64_t)EXO_INVALID_CAP;
        boot_info[3] = is_fs_server ? starting_shard : 0;
        boot_info[4] = fs_shard_count;
        sys_cap_unbind(boot_cap);

        if (sys_cap_transfer(tid, boot_cap, CAP_RIGHT_READ) != 0) {
            sys_cap_revoke(boot_cap);
            if (disk_copy != EXO_INVALID_CAP) sys_cap_revoke(disk_copy);
            if (shell_check_task_alive(tid) == 0) {
                shell_puts(wait_briefly ? "Spawned Task " : "Background Task ");
                shell_print_uint(tid);
                shell_puts(" (");
                shell_puts(filename);
                shell_puts(") [already exited]\n");
            } else {
                abort_spawned_child(tid, "ERROR: Failed to deliver bootstrap frame");
            }
            return;
        }

        if (is_fs_server) {
            cap_id_t saved_disk = worker_disk;
            if (sys_cap_transfer(tid, saved_disk,
                                 CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT) != 0) {
                if (disk_copy != EXO_INVALID_CAP) sys_cap_revoke(disk_copy);
                abort_spawned_child(tid, "ERROR: Failed to delegate CAP_DISK to fs_server.elf");
                return;
            }
            if (!fs_bootstrapping) {
                disk_cap_handle  = EXO_INVALID_CAP;
                pending_disk_cap = saved_disk;
                fs_tid_handle    = tid;
            } else {
                fs_worker_tids[starting_shard] = tid;
                if (starting_shard == 0) fs_tid_handle = tid;
            }

            bool ready = false;
            uint64_t deadline = exo_deadline_ms(SERVICE_READY_TIMEOUT_MS);
            while (!exo_deadline_passed(deadline)) {
                char worker_name[] = "fs_worker_0";
                worker_name[10] = (char)('0' + starting_shard);
                exo_task_t found = fs_bootstrapping
                    ? exo_ns_lookup(ns_tid_handle, USER_SCRATCH_VADDR, worker_name)
                    : exofs_get_server();
                if (found == tid) {
                    if (exo_fs_rpc(tid, USER_SCRATCH_VADDR, FS_OP_LS, NULL,
                                   0, 0, NULL, NULL, 0, NULL, NULL) == 0) {
                        ready            = true;
                        pending_disk_cap = EXO_INVALID_CAP;
                        break;
                    }
                }
                if (!fs_bootstrapping) shell_reclaim_pending_disk();
                if (!fs_bootstrapping && disk_cap_handle == saved_disk) {
                    break;
                }
                if (shell_check_task_alive(tid) == 0) {
                    shell_reclaim_pending_disk();
                    break;
                }
                sys_yield();
            }

            if (!ready) {
                if (disk_cap_handle == saved_disk) {
                    shell_puts("ERROR: fs_server.elf failed to register; CAP_DISK recovered.\n");
                } else {
                    shell_puts("WARNING: fs_server.elf not ready yet (CAP_DISK tracked for late return).\n");
                }
                return;
            }
            shell_puts("Delegated CAP_DISK to fs_server.elf (shell now isolated from raw disk)\n");
        }
        if (is_fs_router) {
            bool ready = false;
            uint64_t deadline = exo_deadline_ms(SERVICE_READY_TIMEOUT_MS);
            while (!exo_deadline_passed(deadline)) {
                if (exo_ns_lookup(ns_tid_handle, USER_SCRATCH_VADDR, "exofs-router") == tid) {
                    if (exo_fs_rpc(tid, USER_SCRATCH_VADDR, FS_OP_LS, NULL,
                                   0, 0, NULL, NULL, 0, NULL, NULL) == 0) {
                        ready = true;
                        break;
                    }
                }
                if (shell_check_task_alive(tid) == 0) break;
                sys_yield();
            }
            if (!ready) {
                if (exo_ns_unregister(ns_tid_handle, USER_SCRATCH_VADDR, "exofs-router", tid) != 0)
                    shell_puts("WARNING: Failed to unregister filesystem router.\n");
                if (shell_check_task_alive(tid) == 0) {
                    shell_puts("ERROR: Filesystem router exited before becoming ready.\n");
                } else {
                    abort_spawned_child(tid, "ERROR: Filesystem router failed to start");
                }
                shell_puts("WARNING: Using fs_server directly; reboot before retrying the router.\n");
                return;
            }
            fs_router_tid_handle = tid;
        }
    }

    shell_puts(wait_briefly ? "Spawned Task " : "Background Task ");
    shell_print_uint(tid);
    shell_puts(" (");
    shell_puts(filename);
    shell_puts(")\n");
    if (wait_briefly) {
        for (int i = 0; i < 20; i++) sys_yield();
    }
}


void cmd_run(const char *filename) { spawn_from_exofs(filename, true); }
void cmd_bg(const char *filename)  { spawn_from_exofs(filename, false); }

bool shell_start_sharded_fs(void) {
    const struct exofs_directory *directory = exofs_read_dir_local();
    if (!directory || directory->shard_count == 0 || directory->shard_count > EXOFS_MAX_SHARDS) {
        shell_puts("ERROR: Invalid filesystem geometry.\n");
        return false;
    }
    fs_shard_count = directory->shard_count; /* Read now: starting a service reads again. */
    if (fs_shard_count == 1) {
        cmd_bg("fs_server.elf");
        if (fs_tid_handle && pending_disk_cap == EXO_INVALID_CAP) cmd_bg("fs_router.elf");
        return fs_router_tid_handle != 0;
    }

    fs_bootstrapping = true;
    for (starting_shard = 0; starting_shard < fs_shard_count; starting_shard++) {
        cmd_bg("fs_server.elf");
        if (!fs_worker_tids[starting_shard] ||
            shell_check_task_alive(fs_worker_tids[starting_shard]) != 1) goto failed;
    }
    cmd_bg("fs_router.elf");
    if (!fs_router_tid_handle || sys_cap_revoke(disk_cap_handle) != 0) goto failed;
    disk_cap_handle = EXO_INVALID_CAP;
    fs_bootstrapping = false;
    return true;

failed:
    shell_puts("ERROR: Sharded filesystem startup failed.\n");
    if (fs_router_tid_handle) sys_kill(inspect_cap_handle, fs_router_tid_handle);
    for (uint32_t i = 0; i < fs_shard_count; i++) {
        if (fs_worker_tids[i]) sys_kill(inspect_cap_handle, fs_worker_tids[i]);
        fs_worker_tids[i] = 0;
    }
    fs_router_tid_handle = 0;
    fs_tid_handle = 0;
    fs_bootstrapping = false;
    return false;
}
