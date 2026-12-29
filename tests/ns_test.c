/* The name server's table (adapters/user/apps/ns.c): who holds a name, what becomes of it
 * when its task is gone, and what keeps the table from being one task's or the
 * programs'. The server's own code runs; which tasks are alive is this test's to say. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../adapters/user/sdk/exo_ns.h"

#define TASKS 64
static bool alive[TASKS];
static int64_t fake_alive(exo_task_t tid) { return tid < TASKS && alive[tid] ? 1 : 0; }

#define sys_task_alive fake_alive
#define _start ns_test_start
#include "../adapters/user/apps/ns.c"

#define ROOT 0
#define USER 1000

static void start(void) {
    memset(registry, 0, sizeof(registry));
    for (int i = 1; i < TASKS; i++) alive[i] = true;
}

static int reg(const char *name, exo_task_t tid, uint64_t uid) {
    return ns_handle_register(name, tid, uid, NULL, NULL);
}

static void test_holding_a_name(void) {
    start();
    assert(reg("", 5, USER) == -1 && reg("svc", 0, USER) == -1);
    assert(ns_handle_lookup("svc") == 0);
    assert(reg("svc", 5, USER) == 0 && ns_handle_lookup("svc") == 5);
    assert(reg("svc", 5, USER) == 0);                      /* again, by the same task */
    assert(reg("svc", 6, USER) == -1 && reg("svc", 6, ROOT) == -1);   /* not while it runs */
    assert(ns_handle_lookup("svc") == 5 && ns_handle_lookup("sv") == 0);
    /* Only its holder lets go of it. */
    assert(ns_handle_unregister("svc", 0, 6) == -1 && ns_handle_unregister("svc", 6, 5) == -1);
    assert(ns_handle_unregister("svc", 5, 5) == 0 && ns_handle_lookup("svc") == 0);
    assert(ns_handle_unregister("svc", 0, 5) == 0);        /* gone already: nothing to do */
    assert(reg("svc", 6, USER) == 0 && ns_handle_lookup("svc") == 6);
}

static void test_a_task_that_is_gone(void) {
    start();
    assert(reg("user-svc", 5, USER) == 0 && reg("root-svc", 6, ROOT) == 0);
    alive[5] = alive[6] = false;
    /* Neither name is handed out: nobody serves it. */
    assert(ns_handle_lookup("user-svc") == 0 && ns_handle_lookup("root-svc") == 0);
    /* A program's name is free for anyone. */
    assert(reg("user-svc", 7, USER + 1) == 0 && ns_handle_lookup("user-svc") == 7);
    /* A name root held is root's to take again, and no program's. */
    assert(reg("root-svc", 8, USER) == -1 && ns_handle_lookup("root-svc") == 0);
    assert(reg("root-svc", 9, ROOT) == 0 && ns_handle_lookup("root-svc") == 9);
    /* And it stays root's the next time. */
    alive[9] = false;
    assert(reg("root-svc", 8, USER) == -1 && reg("root-svc", 10, ROOT) == 0);
    assert(ns_handle_lookup("root-svc") == 10);
    /* What the server keeps to undo a registration its reply could not confirm: the
     * entry as it was, a dead root's name included. */
    alive[10] = false;
    int slot = -1;
    struct ns_entry before = {0};
    assert(ns_handle_register("root-svc", 11, ROOT, &slot, &before) == 0);
    assert(slot >= 0 && before.used && before.tid == 10 && before.uid == ROOT);
    registry[slot] = before;
    assert(ns_handle_lookup("root-svc") == 0 && reg("root-svc", 8, USER) == -1);
}

static void test_no_task_fills_the_table(void) {
    start();
    /* Two names a task, as a filesystem worker has. */
    assert(reg("one", 5, USER) == 0 && reg("two", 5, USER) == 0 && reg("three", 5, USER) == -1);
    assert(reg("one", 5, USER) == 0);
    assert(ns_handle_unregister("one", 0, 5) == 0 && reg("three", 5, USER) == 0);
    assert(reg("r1", 6, ROOT) == 0 && reg("r2", 6, ROOT) == 0 && reg("r3", 6, ROOT) == -1);

    /* Programs, two names each, take what there is but for the last entries, which are
     * root's: a server can always be given a name. */
    start();
    char name[8] = "name-00";
    int taken = 0;
    for (exo_task_t task = 10; task < 30; task++) {
        for (int i = 0; i < 2; i++) {
            name[5] = (char)('0' + taken / 10);
            name[6] = (char)('0' + taken % 10);
            if (reg(name, task, USER) == 0) taken++;
        }
    }
    assert(taken == NS_MAX_ENTRIES - NS_ROOT_RESERVE);
    assert(reg("late", 40, USER) == -1);
    for (int i = 0; i < NS_ROOT_RESERVE; i++) {
        name[0] = 'R';
        name[6] = (char)('0' + i);
        assert(reg(name, (exo_task_t)(41 + i), ROOT) == 0);
    }
    assert(reg("full", 50, ROOT) == -1);                   /* sixteen names is all there are */
    /* The programs end: their names are forgotten and the room is there again. */
    for (exo_task_t task = 10; task < 30; task++) alive[task] = false;
    assert(reg("late", 40, USER) == 0 && ns_handle_lookup("late") == 40);
    assert(ns_handle_lookup("name-00") == 0);
    /* Root's names are not forgotten when root's tasks end: they wait for root. */
    for (exo_task_t task = 41; task < 41 + NS_ROOT_RESERVE; task++) alive[task] = false;
    int used = 0;
    assert(reg("other", 51, USER) == 0);
    for (int i = 0; i < NS_MAX_ENTRIES; i++) used += registry[i].used;
    assert(used == NS_ROOT_RESERVE + 2);
}

int main(void) {
    test_holding_a_name();
    test_a_task_that_is_gone();
    test_no_task_fills_the_table();
    puts("Name server tests passed");
    return 0;
}
