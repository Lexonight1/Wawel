/* A newcpu kernel, of either size. The machine's own linker.ld says where it is entered
 * (_kernel_base) and includes this file. A kernel that does not run at the addresses it is
 * loaded at needs a load address for each section as well (arm_64/linker.ld). */
ENTRY(_start)

PHDRS {
    rx   PT_LOAD FLAGS(5);
    rw   PT_LOAD FLAGS(6);
    urx  PT_LOAD FLAGS(5); /* the built-in user-mode drivers, mapped at 0x40000000 */
}
SECTIONS {
    /* The firmware jumps to the lowest address of the image, not to its entry symbol, so
     * the entry stub is first. */
    . = _kernel_base;
    _kernel_start = .;

    .text : {
        *(.text.boot)
        *(.text.entry)
        *(EXCLUDE_FILE(*shell_loader.o *uart_driver.o *virtio_kbd_driver.o *virtio_gpu_driver.o *init_task.o *init_virt.o *console_task.o *driver_support.o) .text*)
    } :rx

    .rodata : {
        *(EXCLUDE_FILE(*shell_loader.o *uart_driver.o *virtio_kbd_driver.o *virtio_gpu_driver.o *init_task.o *init_virt.o *console_task.o *driver_support.o) .rodata* .srodata*)
    } :rx

    . = ALIGN(4096);

    .data : {
        *(EXCLUDE_FILE(*shell_loader.o *uart_driver.o *virtio_kbd_driver.o *virtio_gpu_driver.o *init_task.o *init_virt.o *console_task.o *driver_support.o) .data* .sdata*)
    } :rw

    /* The built-in user-mode drivers: linked to run at the start of user addresses, and
     * loaded here, where the scheduler maps them from for each task it starts. */
    . = ALIGN(4096);
    _user_phys_start = .;

    .user_text 0x40000000 : AT(_user_phys_start) {
        *shell_loader.o(.text* .rodata* .srodata*)
        *init_task.o(.text* .rodata* .srodata*)
        *init_virt.o(.text* .rodata* .srodata*)
        *uart_driver.o(.text* .rodata* .srodata*)
        *virtio_kbd_driver.o(.text* .rodata* .srodata*)
        *virtio_gpu_driver.o(.text* .rodata* .srodata*)
        *console_task.o(.text* .rodata* .srodata*)
        *driver_support.o(.text* .rodata* .srodata*) /* a 32-bit machine's */
    } :urx

    . = ALIGN(4096);
    _user_phys_end = _user_phys_start + (. - 0x40000000);

    . = _user_phys_end;
    .bss : AT(_user_phys_end) {
        _bss_start = .;
        *(COMMON)
        *(EXCLUDE_FILE(*shell_loader.o *uart_driver.o *virtio_kbd_driver.o *virtio_gpu_driver.o *init_task.o *init_virt.o *console_task.o *driver_support.o) .sbss* .bss*)
        _bss_end = .;
    } :rw

    /* The built-in drivers run from .user_text alone. Writable globals of their own
     * would sit in supervisor-only memory and fault on first use. */
    .user_rw : {
        *shell_loader.o(.data* .sdata* .bss* .sbss*)
        *init_task.o(.data* .sdata* .bss* .sbss*)
        *init_virt.o(.data* .sdata* .bss* .sbss*)
        *uart_driver.o(.data* .sdata* .bss* .sbss*)
        *virtio_kbd_driver.o(.data* .sdata* .bss* .sbss*)
        *virtio_gpu_driver.o(.data* .sdata* .bss* .sbss*)
        *console_task.o(.data* .sdata* .bss* .sbss*)
        *driver_support.o(.data* .sdata* .bss* .sbss*)
    } :rw
    ASSERT(SIZEOF(.user_rw) == 0, "Built-in user-mode drivers must not have writable globals")

    /* Outside .bss: kmain() clears .bss while it stands on this stack. */
    .boot_stack (NOLOAD) : {
        *(.boot_stack)
    } :rw

    . = ALIGN(4096);
    _kernel_end = .;

    /DISCARD/ : { *(.eh_frame .eh_frame.* .comment .note.*) /* and what else this compiler leaves */ }
}
