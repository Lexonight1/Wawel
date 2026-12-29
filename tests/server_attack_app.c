/* An ordinary program tries to end the servers every other program depends on, the name
 * server, the filesystem router and a filesystem worker, with nothing but messages any
 * program may send. tests/server_attack_qemu.py requires all three to be there afterwards.
 *
 * 1. It tells the name server the ID of a capability the name server already owns, as if
 *    it were a request. A server takes what arrives for a request's frame, and revokes
 *    what it cannot use: its own code, if the kernel lets a stranger name it.
 * 2. It sends the router, and then the worker, a request in a frame it gave without the
 *    right to pass it on. The server can then never hand the answer back. */
#include "exo_fs.h"
#include "exo_ns.h"

#define SLOTS       1024U   /* EXO_MAX_CAPS: every slot of the capability table */
#define GENERATIONS 4U      /* a slot's first IDs: a capability made at boot has one */
#define WAIT_MS     1000U

static void wait_ms(uint32_t ms) {
    uint64_t deadline = exo_deadline_ms(ms);
    while (!exo_deadline_passed(deadline)) sys_yield();
}

#define OWN_CAPS 64U
static struct exo_cap_info own[OWN_CAPS];

static bool is_own(cap_id_t id, int64_t held) {
    for (int64_t i = 0; i < held; i++)
        if (own[i].id == id) return true;
    return false;
}

/* How many IDs the kernel let this task put in `server`'s mailbox without owning them or
 * handing anything over. The server takes each out and treats it as a request. */
static uint32_t name_what_it_owns(exo_task_t server) {
    uint32_t delivered = 0;
    int64_t held = sys_caps(EXO_INVALID_CAP, own, OWN_CAPS);
    for (uint32_t pass = 0; pass < 2; pass++) {
        for (uint64_t generation = 1; generation <= GENERATIONS; generation++) {
            for (uint32_t slot = 0; slot < SLOTS; slot++) {
                cap_id_t id = (generation << 16) | slot;
                if (is_own(id, held)) continue;
                if (sys_cap_send(server, id) != 0) continue;
                delivered++;
                /* A mailbox holds four: let the server take this one out. */
                wait_ms(20);
                if (sys_task_alive(server) != 1) return delivered;
            }
        }
    }
    return delivered;
}

/* A listing asked of a server in a frame it is given to read and write, and not to pass
 * on. True if the request was sent. */
static bool ask_without_grant(exo_task_t router) {
    cap_id_t frame = sys_cap_mint_frame(CAP_RIGHT_ALL);
    cap_id_t reply = sys_cap_mint_reply();
    if (!frame || !reply ||
        sys_cap_bind(frame, USER_SCRATCH_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0 ||
        sys_cap_grant(reply, router, CAP_RIGHT_WRITE) != 0) return false;
    struct exo_fs_msg *request = (struct exo_fs_msg *)USER_SCRATCH_VADDR;
    exo_memset(request, 0, sizeof(*request) - FS_MAX_CHUNK);
    request->reply_cap = reply;
    request->seq = 1;
    request->op = FS_OP_LS;
    request->status = -1;
    return sys_cap_unbind(frame) == 0 &&
           sys_cap_transfer(router, frame, CAP_RIGHT_READ | CAP_RIGHT_WRITE) == 0;
}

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
    if (sys_cap_revoke(boot) != 0) sys_exit(1);

    exo_task_t router = exo_ns_lookup(names, USER_SCRATCH_VADDR, "exofs-router");
    if (!router) {
        sys_print("[SERVER ATTACK] could not find the router to begin with\n");
        sys_exit(1);
    }

    exo_task_t worker = exo_ns_lookup(names, USER_SCRATCH_VADDR, "exofs");
    if (!worker) {
        sys_print("[SERVER ATTACK] could not find the worker to begin with\n");
        sys_exit(1);
    }

    uint32_t delivered = name_what_it_owns(names);
    bool names_answer = exo_ns_lookup(names, USER_SCRATCH_VADDR, "exofs-router") == router;

    bool sent = ask_without_grant(router) && ask_without_grant(worker);
    wait_ms(WAIT_MS);
    bool router_alive = sys_task_alive(router) == 1;
    bool worker_alive = sys_task_alive(worker) == 1;

    /* One line, one call: the suite waits for it, and other tasks print meanwhile. */
    char line[200];
    size_t at = put(line, 0, "[SERVER ATTACK] name server ");
    at = put(line, at, names_answer ? "answers" : "gone");
    at = put(line, at, " after ");
    at = put_number(line, at, delivered);
    at = put(line, at, " of its own capabilities named; router ");
    at = put(line, at, router_alive ? "alive" : "gone");
    at = put(line, at, ", worker ");
    at = put(line, at, worker_alive ? "alive" : "gone");
    at = put(line, at, sent ? " after a request neither can answer\n" : ", requests not sent\n");
    line[at] = '\0';
    sys_print(line);
    sys_exit(names_answer && router_alive && worker_alive && sent ? 0 : 1);
}
