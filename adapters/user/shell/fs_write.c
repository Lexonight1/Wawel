#include "fs_internal.h"

void cmd_touch(const char *filename) {
    while (*filename == ' ') filename++;
    if (*filename == '\0') {
        shell_puts("Usage: touch <filename>\n");
        return;
    }

    exo_task_t fs_tid = exofs_get_server();
    if (fs_tid == 0) {
        shell_puts("ERROR: fs_server not running (start 'bg ns.elf' then 'bg fs_server.elf').\n");
        return;
    }

    int status = exo_fs_rpc(fs_tid, USER_SCRATCH_VADDR, FS_OP_TOUCH, filename,
                            0, 0, NULL, NULL, 0, NULL, NULL);
    if (status == 0) {
        shell_puts("Created ");
        shell_puts(filename);
        shell_puts("\n");
    } else if (status == FS_ERR_READONLY) {
        shell_puts("ERROR: Filesystem is read-only.\n");
    } else if (status == FS_ERR_ACCESS) {
        shell_puts("ERROR: Permission denied.\n");
    } else {
        shell_puts("ERROR: Failed to create file (exists, invalid name, or disk full).\n");
    }
}

void cmd_write(const char *args) {
    while (*args == ' ') args++;
    if (*args == '\0') {
        shell_puts("Usage: write <filename> <text>\n");
        return;
    }

    char filename[EXOFS_MAX_NAME];
    size_t nlen = 0;
    while (args[nlen] != '\0' && args[nlen] != ' ' && nlen < EXOFS_MAX_NAME - 1) {
        filename[nlen] = args[nlen];
        nlen++;
    }
    if (args[nlen] != '\0' && args[nlen] != ' ') {
        shell_puts("ERROR: Filename exceeds max length (19 chars).\n");
        return;
    }
    filename[nlen] = '\0';

    const char *text = args + nlen;
    if (*text == ' ') text++;
    if (*text == '\0') {
        shell_puts("Usage: write <filename> <text>\n");
        return;
    }

    exo_task_t fs_tid = exofs_get_server();
    if (fs_tid == 0) {
        shell_puts("ERROR: fs_server not running (start 'bg ns.elf' then 'bg fs_server.elf').\n");
        return;
    }

    char payload[SECTOR_SIZE];
    uint32_t tlen = 0;
    while (text[tlen] != '\0' && tlen < SECTOR_SIZE - 1) {
        payload[tlen] = text[tlen];
        tlen++;
    }
    payload[tlen++] = '\n';

    int status = exo_fs_rpc(fs_tid, USER_SCRATCH_VADDR, FS_OP_WRITE_END, filename,
                            0, tlen, payload, NULL, 0, NULL, NULL);
    if (status == 0) {
        shell_puts("Wrote ");
        shell_print_uint(tlen);
        shell_puts(" bytes to ");
        shell_puts(filename);
        shell_puts("\n");
    } else if (status == FS_ERR_READONLY) {
        shell_puts("ERROR: Filesystem is read-only.\n");
    } else if (status == FS_ERR_ACCESS) {
        shell_puts("ERROR: Permission denied.\n");
    } else {
        shell_puts("ERROR: Failed to write file via fs_server.\n");
    }
}

void cmd_rm(const char *filename) {
    while (*filename == ' ') filename++;
    if (*filename == '\0') {
        shell_puts("Usage: rm <filename>\n");
        return;
    }

    exo_task_t fs_tid = exofs_get_server();
    if (fs_tid == 0) {
        shell_puts("ERROR: fs_server not running (start 'bg ns.elf' then 'bg fs_server.elf').\n");
        return;
    }

    int status = exo_fs_rpc(fs_tid, USER_SCRATCH_VADDR, FS_OP_RM, filename,
                            0, 0, NULL, NULL, 0, NULL, NULL);
    if (status == 0) {
        shell_puts("Removed ");
        shell_puts(filename);
        shell_puts("\n");
    } else if (status == FS_ERR_READONLY) {
        shell_puts("ERROR: Filesystem is read-only.\n");
    } else if (status == FS_ERR_ACCESS) {
        shell_puts("ERROR: Permission denied.\n");
    } else {
        shell_puts("File not found or failed to remove: ");
        shell_puts(filename);
        shell_puts("\n");
    }
}
