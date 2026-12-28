#include "shell.h"
#include "user/sdk/exo_ipc.h"

static const char *cap_type_name(uint32_t type) {
    switch (type) {
    case CAP_FRAME:   return "FRAME  ";
    case CAP_IRQ:     return "IRQ    ";
    case CAP_MMIO:    return "MMIO   ";
    case CAP_DISK:    return "DISK   ";
    case CAP_INSPECT: return "INSPECT";
    case CAP_REPLY:   return "REPLY  ";
    case CAP_ENDPOINT: return "ENDPNT ";
    case CAP_SYNC_REPLY: return "SYNCREP";
    case CAP_TIME_SLICE: return "SLICE  ";
    case CAP_TIME_POOL:  return "SLICES ";
    default:          return "UNKNOWN";
    }
}

void cmd_ps(void) {
    struct exo_task_info list[MAX_TASKS];
    int64_t count = sys_ps(inspect_cap_handle, list, MAX_TASKS);
    if (count < 0) {
        shell_puts("ERROR: sys_ps denied\n");
        return;
    }

    shell_puts("ID   STATE      SLICES  NAME\n");
    for (int64_t i = 0; i < count; i++) {
        shell_print_uint(list[i].id);
        shell_puts("    ");
        if (list[i].state == TASK_RUNNABLE) {
            shell_puts("RUNNABLE   ");
        } else if (list[i].state == TASK_ZOMBIE) {
            shell_puts("ZOMBIE     ");
        } else if (list[i].state == TASK_LOADING) {
            shell_puts("LOADING    ");
        } else if (list[i].state == TASK_SENDING) {
            shell_puts("SENDING    ");
        } else if (list[i].state == TASK_RECEIVING) {
            shell_puts("RECEIVING  ");
        } else if (list[i].state == TASK_REPLY_WAIT) {
            shell_puts("REPLY_WAIT ");
        } else {
            shell_puts("UNUSED     ");
        }
        shell_print_uint(list[i].slices);
        shell_puts("       ");
        shell_puts(list[i].name);
        shell_puts("\n");
    }
}

void cmd_caps(cap_id_t insp_cap) {
    struct exo_cap_info list[64];
    int64_t count = sys_caps(insp_cap, list, 64);
    if (count < 0) {
        shell_puts("ERROR: sys_caps denied\n");
        return;
    }

    shell_puts("CAP_ID              OWNER  TYPE     RIGHTS  RESOURCE\n");
    for (int64_t i = 0; i < count; i++) {
        shell_print_hex(list[i].id);
        shell_puts("  ");
        shell_print_uint(list[i].owner);
        shell_puts("      ");
        shell_puts(cap_type_name(list[i].type));
        shell_puts("  ");
        shell_print_hex(list[i].rights);
        shell_puts("  ");
        shell_print_hex(list[i].resource);
        shell_puts("\n");
    }
}

void cmd_alloc(void) {
    cap_id_t frame_cap = sys_cap_mint_frame(CAP_RIGHT_READ | CAP_RIGHT_WRITE);
    if (frame_cap == EXO_INVALID_CAP) {
        shell_puts("ERROR: sys_cap_mint_frame failed\n");
        return;
    }

    uint64_t vaddr = 0x71000000ULL;
    if (sys_cap_bind(frame_cap, vaddr, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
        shell_puts("ERROR: sys_cap_bind failed\n");
        sys_cap_revoke(frame_cap);
        return;
    }

    volatile uint64_t *ptr = (volatile uint64_t *)vaddr;
    uint64_t before = *ptr;
    *ptr = 0xCAFEBABE12345678ULL;
    uint64_t after = *ptr;

    shell_puts("Minted CAP_FRAME ");
    shell_print_hex(frame_cap);
    shell_puts(" -> zero-scrubbed=");
    shell_print_hex(before);
    shell_puts(", wrote=");
    shell_print_hex(after);
    shell_puts("\n");

    sys_cap_revoke(frame_cap);
    shell_puts("Revoked frame capability cleanly.\n");
}

void cmd_kill(const char *arg) {
    while (*arg == ' ') arg++;
    if (*arg < '0' || *arg > '9') {
        shell_puts("Usage: kill <tid>\n");
        return;
    }

    uint64_t tid = 0;
    while (*arg >= '0' && *arg <= '9') {
        tid = tid * 10 + (uint64_t)(*arg - '0');
        arg++;
    }

    if (sys_kill(inspect_cap_handle, (exo_task_t)tid) == 0) {
        shell_puts("Terminated Task ");
        shell_print_uint(tid);
        shell_puts("\n");
        sys_yield(); /* Let scheduler reap the zombie's address space and kernel stack at once */
    } else {
        shell_puts("ERROR: Failed to kill Task ");
        shell_print_uint(tid);
        shell_puts("\n");
    }
}

#ifdef EXO_TRACE
/* A number in hexadecimal, without leading zeroes, and a space after it. */
static char *put_hex(char *at, uint64_t value) {
    char digits[16];
    int count = 0;
    do {
        digits[count++] = "0123456789abcdef"[value & 15];
        value >>= 4;
    } while (value);
    while (count) *at++ = digits[--count];
    *at++ = ' ';
    return at;
}

/* A line of the read-out: `label` and then `count` numbers. It is written with one call,
 * so that no other task's output lands in it, and to the console alone: the lines are
 * for a program to read, there are thousands of them, and drawing and scrolling each on
 * the display took a PC under KVM 7 ms a line, half a minute for a full ring. */
static void trace_line(const char *label, const uint64_t *numbers, int count) {
    static char line[16 + 6 * 17 + 2];
    char *at = line;
    while (*label) *at++ = *label++;
    for (int i = 0; i < count; i++) at = put_hex(at, numbers[i]);
    at[-1] = '\n';
    sys_write(1, line, (size_t)(at - line));
}

/* `trace`: read the kernel's flight recorder out and print it, one event a line, six
 * numbers each: time, CPU, type, task, and the event's two values (core/trace/trace.h).
 * The numbers are for a program to read (tests/trace_report.py); the first event is the
 * header, with the counter's rate and how many events were lost. The recording stops at
 * the first read and goes on when a read comes back short, so the printing does not
 * fill the ring it is emptying. The events are not put on the stack: there is a page of
 * it, and they are two kilobytes. */
void cmd_trace(void) {
    enum { BATCH = 64 };
    static struct exo_trace_event events[BATCH];
    uint64_t total = 0;
    int64_t count;
    trace_line("[trace] begin ", 0, 0);
    do {
        count = sys_trace_read(inspect_cap_handle, events, BATCH);
        if (count < 0) {
            shell_puts("[trace] ERROR: the read was refused\n");
            return;
        }
        for (int64_t i = 0; i < count; i++) {
            const struct exo_trace_event *event = &events[i];
            trace_line("[trace] ", (uint64_t[]){event->time, event->cpu, event->type, event->task,
                                                event->arg0, event->arg1}, 6);
        }
        total += (uint64_t)count;
    } while (count == BATCH);
    trace_line("[trace] end ", &total, 1);
    shell_puts("Trace: ");
    shell_print_uint(total);
    shell_puts(" events written to the console.\n");
}
#endif
