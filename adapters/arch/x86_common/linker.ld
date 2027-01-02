ENTRY(kmain)

PHDRS {
    rx   PT_LOAD FLAGS(5); /* Kernel R_E (Supervisor-only) */
    rw   PT_LOAD FLAGS(6); /* Kernel RW_ (Supervisor-only) */
    urx  PT_LOAD FLAGS(5); /* Ring-3 drivers R_E (mapped at 0x40000000) */
}

SECTIONS {
    . = 0x100000;
    _kernel_start = .;

    .text : {
        *(.text.entry)
        *(EXCLUDE_FILE(*kbd_driver.o *shell_loader.o *ahci_probe.o *init_task.o *init_pc.o *console_task.o *driver_support.o) .text*)
    } :rx

    .rodata : {
        *(EXCLUDE_FILE(*kbd_driver.o *shell_loader.o *ahci_probe.o *init_task.o *init_pc.o *console_task.o *driver_support.o) .rodata*)
    } :rx

    . = ALIGN(4096);

    .data : {
        *(EXCLUDE_FILE(*kbd_driver.o *shell_loader.o *ahci_probe.o *init_task.o *init_pc.o *console_task.o *driver_support.o) .data*)
    } :rw

    . = ALIGN(4096);
    _user_phys_start = .;

    .user_text 0x40000000 : AT(_user_phys_start) {
        *kbd_driver.o(.text* .rodata*)
        *shell_loader.o(.text* .rodata*)
        *init_task.o(.text* .rodata*)
        *init_pc.o(.text* .rodata*)
        *ahci_probe.o(.text* .rodata*)
        *console_task.o(.text* .rodata*)
        *driver_support.o(.text* .rodata*) /* a 32-bit machine's */
    } :urx

    . = ALIGN(4096);
    _user_phys_end = _user_phys_start + (. - 0x40000000);

    . = _user_phys_end;
    .bss : AT(_user_phys_end) {
        _bss_start = .;
        *(COMMON)
        *(EXCLUDE_FILE(*kbd_driver.o *shell_loader.o *ahci_probe.o *init_task.o *init_pc.o *console_task.o *driver_support.o) .bss*)
        _bss_end = .;
    } :rw

    /* Built-in Ring-3 drivers run from .user_text alone. Writable globals of
     * theirs would sit in supervisor-only memory and fault on first use. */
    .user_rw : {
        *kbd_driver.o(.data* .bss*)
        *shell_loader.o(.data* .bss*)
        *init_task.o(.data* .bss*)
        *init_pc.o(.data* .bss*)
        *ahci_probe.o(.data* .bss*)
        *console_task.o(.data* .bss*)
        *driver_support.o(.data* .bss*) /* a 32-bit machine's */
    } :rw
    ASSERT(SIZEOF(.user_rw) == 0, "Built-in Ring-3 drivers must not have writable globals")

    . = ALIGN(4096);
    _kernel_end = .;

    /* No unwinder is present; omit unwind tables to fit the boot image. */
    /DISCARD/ : { *(.eh_frame .eh_frame.*) }
}
