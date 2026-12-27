ENTRY(_start)

PHDRS {
    rx PT_LOAD FLAGS(5); /* R_E: code & read-only constants (non-writable) */
    rw PT_LOAD FLAGS(6); /* RW_: writable data & .bss (NX non-executable) */
}

SECTIONS {
    . = 0x40000000;

    .text : {
        *(.text.entry)
        *(.text*)
    } :rx

    .rodata : {
        *(.rodata*)
    } :rx

    . = ALIGN(4096);

    .data : {
        *(.data*)
    } :rw

    .bss : {
        *(COMMON)
        *(.bss*)
    } :rw
}
