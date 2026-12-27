/* Takes a page fault on purpose: tests/user_fault_qemu.py checks that the kernel reports
 * it, ends this task and carries on. */
#include "exo_user.h"

__attribute__((section(".text.entry"), noreturn, no_stack_protector))
void _start(void) {
    /* A task may always list itself: the entry carries the name it was spawned under.
     * The line is printed with one call. Other tasks print at the same time (the shell
     * is announcing this one), and only a single sys_print() is never interleaved. */
    struct exo_task_info self;
    if (sys_ps(EXO_INVALID_CAP, &self, 1) == 1) {
        char line[64] = "[USER FAULT TEST] my name is ";
        size_t at = 0;
        while (line[at]) at++;
        for (size_t i = 0; i < sizeof(self.name) && self.name[i]; i++) line[at++] = self.name[i];
        line[at++] = '\n';
        line[at] = '\0';
        sys_print(line);
    }
    sys_print("[USER FAULT TEST] about to fault\n");
    /* Below the user address map: mapped for the kernel only. */
    *(volatile uint64_t *)0x1000 = 1;
    sys_print("[USER FAULT TEST] survived the fault\n");
    sys_exit(1);
}
