; boot/bios_io.inc - 16-bit BIOS teletype & chunked LBA disk read routines

bios_print16:
    push ax
    push bx
    mov ah, 0x0E
    xor bh, bh
.loop:
    lodsb
    test al, al
    jz .done
    int 0x10
    jmp .loop
.done:
    pop bx
    pop ax
    ret

; Stage 1 interface: Read CX sectors at LBA EAX into ES:BX
disk_read_sectors:
    push eax
    push bx
    push cx
    push dx
    push si

    mov [dap_count], cx
    mov [dap_off], bx
    mov [dap_seg], es
    mov [dap_lba_lo], eax
    mov dword [dap_lba_hi], 0

    mov si, dap_packet
    mov ah, 0x42
    mov dl, [BOOT_DRIVE_ADDR]
    int 0x13
    jc .fail

    pop si
    pop dx
    pop cx
    pop bx
    pop eax
    clc
    ret

.fail:
    pop si
    pop dx
    pop cx
    pop bx
    pop eax
    stc
    ret

; Stage 2 interface: Read CX sectors at LBA EAX into linear address EDI in 64-sector chunks.
; Multi-chunk reads require a 32 KiB-aligned EDI; shorter reads must not cross a 64 KiB boundary.
bios_read_lba:
    push es
    push eax
    push ebx
    push ecx
    push edi

.chunk_loop:
    test cx, cx
    jz .ok

    push cx
    cmp cx, 64
    jbe .do_read
    mov cx, 64
.do_read:
    mov ebx, edi
    shr ebx, 4
    mov es, bx
    mov bx, di
    and bx, 0x0F
    call disk_read_sectors
    pop dx                  ; DX = original remaining sector count
    jc .err

    ; Advance LBA (EAX), linear dest (EDI), and remaining count (CX)
    movzx ebx, cx
    add eax, ebx
    shl ebx, 9              ; * 512 bytes
    add edi, ebx
    sub dx, cx
    mov cx, dx
    jmp .chunk_loop

.ok:
    pop edi
    pop ecx
    pop ebx
    pop eax
    pop es
    clc
    ret

.err:
    pop edi
    pop ecx
    pop ebx
    pop eax
    pop es
    stc
    ret

align 4
dap_packet:
    db 0x10
    db 0x00
dap_count:
    dw 0
dap_off:
    dw 0
dap_seg:
    dw 0
dap_lba_lo:
    dd 0
dap_lba_hi:
    dd 0
