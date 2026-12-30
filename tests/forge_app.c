/* Prints what a task would print to pass for the kernel, or to take over the terminal
 * its text is read on: tests/console_switch_qemu.py requires the serial port to carry a
 * question mark for each byte of it that is no text, and the log's window to show the
 * line in the tasks' colour. */
#include "exo_user.h"

__attribute__((section(".text.entry"), noreturn, no_stack_protector))
void _start(void) {
    /* Clear the screen, go to its first row, return to the line's start, a line that
     * reads like the kernel's, a bell, and a byte from beyond ASCII. One call, so that
     * no other task's text lands inside it. */
    sys_print("\x1b[2J\x1b[H\r[BOOT] forged by a task\a\x9b\n[FORGE TEST] printed\n");
    sys_exit(0);
}
