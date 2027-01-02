#include "shell.h"
#include "exo_ipc.h"
#include "exo_ns.h"
#include "exo_config.h"

#define IPC_REPLY_TIMEOUT_MS 2000U

static uint64_t ipc_next_seq = 1;

void cmd_ipc(const char *args) {
    while (*args == ' ') args++;
    if (*args == '\0') {
        shell_puts("Usage: ipc <service|tid> <message>\n");
        return;
    }

    char target[NS_MAX_NAME];
    size_t tlen = 0;
    while (args[tlen] != '\0' && args[tlen] != ' ' && tlen < NS_MAX_NAME - 1) {
        target[tlen] = args[tlen];
        tlen++;
    }
    target[tlen] = '\0';

    args += tlen;
    if (*args == ' ') args++;
    if (*args == '\0') {
        shell_puts("Usage: ipc <service|tid> <message>\n");
        return;
    }

    exo_task_t tid = 0;
    if (target[0] >= '0' && target[0] <= '9') {
        for (size_t i = 0; target[i] != '\0'; i++) {
            if (target[i] < '0' || target[i] > '9') {
                shell_puts("ERROR: Invalid numeric TID.\n");
                return;
            }
            tid = tid * 10 + (uint64_t)(target[i] - '0');
        }
    } else {
        if (ns_tid_handle == 0) {
            shell_puts("ERROR: Name Service not running (start with 'bg ns.elf').\n");
            return;
        }
        tid = exo_ns_lookup(ns_tid_handle, USER_SCRATCH_VADDR, target);
        if (tid == 0) {
            shell_puts("ERROR: Service not found: ");
            shell_puts(target);
            shell_puts("\n");
            return;
        }
    }

    cap_id_t msg_cap = sys_cap_mint_frame(CAP_RIGHT_ALL);
    cap_id_t reply_cap = sys_cap_mint_reply();
    if (msg_cap == EXO_INVALID_CAP || reply_cap == EXO_INVALID_CAP) {
        if (msg_cap != EXO_INVALID_CAP) sys_cap_revoke(msg_cap);
        if (reply_cap != EXO_INVALID_CAP) sys_cap_revoke(reply_cap);
        shell_puts("ERROR: Failed to mint IPC capabilities.\n");
        return;
    }

    uint64_t vaddr = USER_SCRATCH_VADDR;
    if (sys_cap_bind(msg_cap, vaddr, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
        sys_cap_revoke(reply_cap);
        sys_cap_revoke(msg_cap);
        shell_puts("ERROR: Failed to map IPC buffer.\n");
        return;
    }

    if (sys_cap_grant(reply_cap, tid, CAP_RIGHT_WRITE) != 0) {
        sys_cap_revoke(reply_cap);
        sys_cap_revoke(msg_cap);
        shell_puts("ERROR: Target Task ");
        shell_print_uint(tid);
        shell_puts(" does not exist.\n");
        return;
    }

    uint64_t seq = ipc_next_seq++;
    struct exo_ipc_msg *pkt = (struct exo_ipc_msg *)(uintptr_t)vaddr;
    pkt->reply_cap = reply_cap;
    pkt->seq = seq;
    int len = 0;
    while (args[len] != '\0' && len < 127) {
        pkt->text[len] = args[len];
        len++;
    }
    pkt->text[len] = '\0';
    sys_cap_unbind(msg_cap);

    if (sys_cap_transfer(tid, msg_cap, CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT) != 0) {
        sys_cap_revoke(reply_cap);
        sys_cap_revoke(msg_cap);
        shell_puts("ERROR: Failed to deliver IPC message to Task ");
        shell_print_uint(tid);
        shell_puts("\n");
        return;
    }

    bool got_reply = false;
    uint64_t deadline = exo_deadline_ms(IPC_REPLY_TIMEOUT_MS);
    while (!exo_deadline_passed(deadline)) {
        if (sys_cap_recv_id(msg_cap) == msg_cap) {
            got_reply = true;
            break;
        }
        if (sys_task_alive(tid) != 1) break;
        sys_yield();
    }

    if (!got_reply) {
        sys_cap_revoke(reply_cap);
        if (sys_cap_recv_id(msg_cap) == msg_cap) {
            got_reply = true;
        } else {
            shell_puts("ERROR: IPC reply timed out.\n");
            return;
        }
    }

    if (sys_cap_bind(msg_cap, vaddr, CAP_RIGHT_READ) == 0) {
        if (pkt->seq == seq) {
            char reply[256];
            int i = 0;
            while (i < 255 && pkt->text[i] != '\0') {
                reply[i] = pkt->text[i];
                i++;
            }
            reply[i] = '\0';
            shell_puts(reply);
            shell_puts("\n");
        }
    }
    sys_cap_revoke(msg_cap);
}
