/* Leaves a trail for the flight recorder: tests/trace_qemu.py looks for exactly these
 * events of this task, in this order, in a kernel built with -DEXO_TRACE. Three stamps
 * of its own; between the first two, five calls that return at once with a known
 * result; after the second, a call that gives the CPU away and so has no exit; then a
 * read of the recorder itself, which it has no right to and must be refused. */
#include "exo_user.h"

#define TRAIL 0x7ACEULL

__attribute__((section(".text.entry"), noreturn, no_stack_protector))
void _start(void) {
    if (sys_trace(TRAIL, 1) != 0) {
        sys_print("[TRACE APP] this kernel records no trace\n");
        sys_exit(1);
    }
    for (int i = 0; i < 5; i++) sys_getpid();
    sys_trace(TRAIL, 2);
    sys_yield();
    sys_trace(TRAIL, 3);
    /* The record shows every task's calls: reading it is for the holder of the right to
     * inspect tasks, which this program is not. */
    static struct exo_trace_event event;
    if (sys_trace_read(EXO_INVALID_CAP, &event, 1) != -1) {
        sys_print("[TRACE APP] FAIL: the recorder was read without the right to\n");
        sys_exit(1);
    }
    sys_print("[TRACE APP] done\n");
    sys_exit(0);
}
