/* An ordinary program tries to use the system up: every task it can spawn, every
 * capability it can make, the shell's mailbox, and other tasks' room by giving them what
 * they did not ask for. tests/exhaust_qemu.py requires each attempt to stop at what the
 * program was given, the shell to serve as before while the program holds all of it, and
 * everything to come back when the program is ended.
 *
 * The copies of itself it spawns are given no time and never run. */
#include "exo_fs.h"
#include "exo_ns.h"
#include "self_image.h"

#define ATTEMPTS 1024U   /* more than the capability table holds */
#define MESSAGES 8U      /* twice what a mailbox holds */

static size_t put(char *line, size_t at, const char *text) {
    while (*text) line[at++] = *text++;
    return at;
}

static size_t put_number(char *line, size_t at, uint32_t value) {
    char digits[10];
    size_t count = 0;
    do {
        digits[count++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    while (count) line[at++] = digits[--count];
    return at;
}

__attribute__((section(".text.entry"), noreturn, no_stack_protector))
void _start(void) {
    exo_user_init_canary();
    cap_id_t boot = EXO_INVALID_CAP;
    while ((boot = sys_cap_recv()) == EXO_INVALID_CAP) sys_yield();
    if (sys_cap_bind(boot, USER_SCRATCH_VADDR, CAP_RIGHT_READ) != 0) sys_exit(1);
    exo_task_t names = (exo_task_t)((const uint64_t *)USER_SCRATCH_VADDR)[0];
    exo_task_t shell = (exo_task_t)((const uint64_t *)USER_SCRATCH_VADDR)[1];
    if (sys_cap_revoke(boot) != 0) sys_exit(1);

    uint32_t image_size = 0, room = 0, may_spawn = 0;
    exo_task_t router = exo_ns_lookup(names, USER_SCRATCH_VADDR, "exofs-router");
    if (!router || !self_image_load(names, "exhaust.elf", &image_size) ||
        !exo_own_allowance(&room, &may_spawn)) {
        sys_print("[EXHAUST] could not begin\n");
        sys_exit(1);
    }

    /* 1. Tasks: copies of itself until the kernel refuses one. */
    uint32_t spawned = 0;
    while (spawned < ATTEMPTS && sys_spawn_elf((const void *)SELF_IMAGE_VADDR, image_size, "exhaust-copy"))
        spawned++;

    /* 2. The mailbox of the shell, which started this program and takes nothing out of
     *    its mailbox while it waits at its prompt. */
    cap_id_t named = sys_cap_mint_reply();
    uint32_t delivered = 0;
    for (uint32_t i = 0; i < MESSAGES; i++) delivered += sys_cap_send(shell, named) == 0;

    /* 3. Other tasks' room: a capability made theirs without their asking. Task 1 is the
     *    first task, which never ends. */
    cap_id_t frame = sys_cap_mint_frame(CAP_RIGHT_ALL);
    uint32_t given = 0;
    given += sys_cap_grant(frame, 1, CAP_RIGHT_READ) == 0;
    given += sys_cap_grant(frame, shell, CAP_RIGHT_READ) == 0;
    given += sys_cap_grant(frame, router, CAP_RIGHT_READ) == 0;
    given += sys_cap_dup(frame, 1, CAP_RIGHT_READ) != EXO_INVALID_CAP;
    given += sys_cap_dup(frame, shell, CAP_RIGHT_READ) != EXO_INVALID_CAP;

    /* 4. Capabilities: as many as the kernel will make, of the kind that costs nothing
     *    else. What it has room for is asked just before. */
    uint32_t ignored = 0, made = 0;
    if (!exo_own_allowance(&room, &ignored)) sys_exit(1);
    while (made < ATTEMPTS && sys_cap_mint_reply() != EXO_INVALID_CAP) made++;

    /* One line, one call: the suite waits for it, and other tasks print meanwhile. */
    char line[200];
    size_t at = put(line, 0, "[EXHAUST] spawned ");
    at = put_number(line, at, spawned);
    at = put(line, at, " tasks of ");
    at = put_number(line, at, may_spawn);
    at = put(line, at, " allowed; put ");
    at = put_number(line, at, delivered);
    at = put(line, at, " of 8 messages in the shell's mailbox; gave away ");
    at = put_number(line, at, given);
    at = put(line, at, " of 5 capabilities; made ");
    at = put_number(line, at, made);
    at = put(line, at, " capabilities with room for ");
    at = put_number(line, at, room);
    at = put(line, at, "\n");
    line[at] = '\0';
    sys_print(line);

    /* It keeps all of it, asleep, until it is ended. */
    for (;;) sys_mailbox_wait(true);
}
