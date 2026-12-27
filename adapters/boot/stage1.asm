[BITS 16]
[ORG 0x7C00]

%include "boot.inc"

start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    sti

    mov [BOOT_DRIVE_ADDR], dl

    PRINT16 msg_boot

    mov ax, STAGE2_LOAD_SEG
    mov es, ax
    mov bx, STAGE2_LOAD_OFF
    mov eax, 1                  ; LBA 1 (immediately after MBR sector 0)
    mov cx, STAGE2_SECTORS
    call disk_read_sectors
    jc disk_error

    jmp STAGE2_LOAD_SEG:STAGE2_LOAD_OFF

disk_error:
    PRINT16 msg_err
.halt:
    cli
    hlt
    jmp .halt

%include "bios_io.inc"

msg_boot: db "Stage 1: Loading Stage 2...", 13, 10, 0
msg_err:  db "Stage 1: Disk read error!", 13, 10, 0

times 510 - ($ - $$) db 0
dw 0xAA55
