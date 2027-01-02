/* Where the kernel starts on newcpu. Say here who enters it, in which mode, and with what
 * in which register. */
#include "frame_layout.h"

    .section .text.boot, "ax"
    .globl _start
_start:
#error "blank: interrupts off; where traps arrive (newcpu_trap_entry); the stack newcpu_boot_stack_top"
#error "blank: what the firmware gave into newcpu_boot_info; this CPU's structure, newcpu_cpus[0]"
#error "blank: kmain(&newcpu_boot_info), and a halt if it returns. kmain() clears .bss, so that is not done here"

/* Where every other CPU starts once arch_smp_init() has had it started: its stack is the
 * one its struct newcpu_cpu names (CPU_IDLE_STACK), and it goes on in C. */
    .globl newcpu_secondary_entry
newcpu_secondary_entry:
#error "blank: as above, then newcpu_secondary_main(); nothing on a machine of one CPU"

/* Not in .bss, which kmain() clears while it stands here. */
    .section .boot_stack, "aw", %nobits
    .balign 16
    .space  16384
    .globl newcpu_boot_stack_top
newcpu_boot_stack_top:
