/* Where the kernel starts on RISC-V. The firmware (OpenSBI) enters here in supervisor
 * mode on one hart, with paging off and interrupts off:
 *
 *   a0  this hart's ID
 *   a1  the address of the device tree
 *
 * (the RISC-V Supervisor Binary Interface, and OpenSBI's fw_dynamic firmware). The stub
 * leaves both in riscv_boot_info, takes a stack, and calls kmain() with that structure. */
#include "frame_layout.h"

    .option norelax

    .section .text.boot, "ax"
    .globl _start
_start:
    csrw    sie, zero               /* no interrupt source enabled */
    csrci   sstatus, 2              /* sstatus.SIE: interrupts off */
    la      t0, riscv_trap_entry
    csrw    stvec, t0
    la      sp, riscv_boot_stack_top
    la      t0, riscv_boot_info
    STORE   a0, 0(t0)
    STORE   a1, WORD(t0)
    la      tp, riscv_cpus          /* in the kernel tp is this CPU's structure: the boot CPU's is the first */
    csrw    sscratch, zero          /* and sscratch is 0 (cpu_local.h) */
    mv      a0, t0
    call    kmain
1:  wfi
    j       1b

/* Where every other hart starts, when the boot hart asks the firmware to start it
 * (arch_smp_init()): supervisor mode, paging and interrupts off, a0 = its hart ID and
 * a1 = its struct riscv_cpu. It takes the idle stack that structure names. */
    .globl riscv_secondary_entry
riscv_secondary_entry:
    csrw    sie, zero
    csrci   sstatus, 2
    la      t0, riscv_trap_entry
    csrw    stvec, t0
    mv      tp, a1
    csrw    sscratch, zero
    LOAD    sp, CPU_IDLE_STACK(tp)
    call    riscv_secondary_main
1:  wfi
    j       1b

    .section .boot_stack, "aw", @nobits
    .balign 16
    .space  16384
    .globl riscv_boot_stack_top
riscv_boot_stack_top:
