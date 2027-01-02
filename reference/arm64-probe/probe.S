/* A probe, not part of the system: says over the PL011 how QEMU enters an ELF kernel. */
.section .text.entry
.global _start
_start:
    mov   x20, x0                 /* what was in x0 */
    mov   x21, x1
    ldr   x19, =0x09000000        /* PL011 data register */
    adr   x0, s_el;   bl puts;  mrs x0, CurrentEL;          bl hex
    adr   x0, s_x0;   bl puts;  mov x0, x20;                bl hex
    adr   x0, s_x1;   bl puts;  mov x0, x21;                bl hex
    adr   x0, s_daif; bl puts;  mrs x0, DAIF;               bl hex
    adr   x0, s_sctlr; bl puts; mrs x0, SCTLR_EL1;          bl hex
    adr   x0, s_spsel; bl puts; mrs x0, SPSel;              bl hex
    adr   x0, s_mmfr1; bl puts; mrs x0, ID_AA64MMFR1_EL1;   bl hex
    adr   x0, s_isar0; bl puts; mrs x0, ID_AA64ISAR0_EL1;   bl hex
    adr   x0, s_pfr0;  bl puts; mrs x0, ID_AA64PFR0_EL1;    bl hex
    adr   x0, s_midr;  bl puts; mrs x0, MIDR_EL1;           bl hex
    adr   x0, s_mpidr; bl puts; mrs x0, MPIDR_EL1;          bl hex
    adr   x0, s_frq;   bl puts; mrs x0, CNTFRQ_EL0;         bl hex
    adr   x0, s_dtb;   bl puts; ldr x1, =0x40000000; ldr w0, [x1]; bl hex
    adr   x0, s_pc;    bl puts; adr x0, _start;             bl hex
    adr   x0, s_done;  bl puts
1:  wfi
    b 1b
puts:                             /* x0 = string */
    ldrb  w1, [x0], #1
    cbz   w1, 2f
    strb  w1, [x19]
    b     puts
2:  ret
hex:                              /* x0 = value, 16 digits and a newline */
    mov   x2, #60
3:  lsr   x1, x0, x2
    and   x1, x1, #15
    cmp   x1, #10
    add   x3, x1, #'0'
    add   x4, x1, #('a' - 10)
    csel  x1, x3, x4, lo
    strb  w1, [x19]
    subs  x2, x2, #4
    b.ge  3b
    mov   w1, #'\n'
    strb  w1, [x19]
    ret
s_el:    .asciz "CurrentEL        "
s_x0:    .asciz "x0               "
s_x1:    .asciz "x1               "
s_daif:  .asciz "DAIF             "
s_sctlr: .asciz "SCTLR_EL1        "
s_spsel: .asciz "SPSel            "
s_mmfr1: .asciz "ID_AA64MMFR1_EL1 "
s_isar0: .asciz "ID_AA64ISAR0_EL1 "
s_pfr0:  .asciz "ID_AA64PFR0_EL1  "
s_midr:  .asciz "MIDR_EL1         "
s_mpidr: .asciz "MPIDR_EL1        "
s_frq:   .asciz "CNTFRQ_EL0       "
s_dtb:   .asciz "word at 40000000 "
s_pc:    .asciz "entered at       "
s_done:  .asciz "PROBE DONE\n"
