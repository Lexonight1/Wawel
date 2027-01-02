; boot/stage2.asm - From the BIOS to the kernel: the memory map, the kernel's image, the
; page tables it starts on, and the CPU mode it runs in. X86_BITS, from the machine's
; arch.mk, says which: 64 for long mode, 32 for protected mode with the same PAE paging.
%include "boot.inc"

%ifndef X86_BITS
%error "X86_BITS is not given: 32 or 64"
%endif

[BITS 16]
[ORG STAGE2_LOAD_ADDR]

    jmp short stage2_start
    db "EXK2"
kernel_sectors:
    dd 0                         ; Patched by the disk image builder
boot_volume_id:
    times 16 db 0                ; Patched once when the boot image is built

stage2_start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, STAGE2_LOAD_ADDR
    sti

    PRINT16 msg_s2

    ; Initialize boot_info structure at 0x5000
    mov di, BOOT_INFO_ADDR
    mov cx, boot_info_size
    xor al, al
    rep stosb

    mov dword [BOOT_INFO_ADDR + boot_info.magic], BOOT_MAGIC
    mov dword [BOOT_INFO_ADDR + boot_info.kernel_phys], KERNEL_ENTRY
    mov dword [BOOT_INFO_ADDR + boot_info.kernel_phys + 4], 0
    call detect_e820
    jc .e820_fail

    call check_cpu
    jc .wrong_cpu

    mov si, boot_volume_id
    mov di, BOOT_INFO_ADDR + boot_info.boot_volume_id
    mov cx, 16
    cld
    rep movsb

    mov eax, EXOFS_BASE_LBA
    mov cx, 1
    mov edi, BOOT_SECTOR_BUFFER
    call bios_read_lba
    jc .disk_fail
    mov si, BOOT_SECTOR_BUFFER
    mov di, BOOT_INFO_ADDR + boot_info.boot_fs_header
    mov cx, 16
    cld
    rep movsb

    mov eax, [kernel_sectors]
    test eax, eax
    jz .size_fail
    cmp eax, KERNEL_MAX_SECTORS
    ja .size_fail
    shl eax, 9
    mov [BOOT_INFO_ADDR + boot_info.kernel_size], eax
    mov dword [BOOT_INFO_ADDR + boot_info.kernel_size + 4], 0
    add eax, KERNEL_LOAD_ADDR
    push eax
    int 0x12                     ; Conventional memory in KiB
    movzx edx, ax
    shl edx, 10
    pop eax
    cmp eax, edx
    ja .size_fail
    movzx edx, word [0x40E]     ; EBDA segment, if present
    shl edx, 4
    test edx, edx
    jz .load
    cmp eax, edx
    ja .size_fail

.load:
    ; The original slot is followed on disk by the shell and ExoFS, not the tail.
    mov eax, 1 + STAGE2_SECTORS
    mov cx, [kernel_sectors]
    cmp cx, KERNEL_HEAD_SECTORS
    jbe .read_head
    mov cx, KERNEL_HEAD_SECTORS
.read_head:
    mov edi, KERNEL_LOAD_ADDR
    call bios_read_lba
    jc .disk_fail
    mov cx, [kernel_sectors]
    cmp cx, KERNEL_HEAD_SECTORS
    jbe .kernel_loaded
    sub cx, KERNEL_HEAD_SECTORS
    mov eax, KERNEL_TAIL_LBA
    mov edi, KERNEL_LOAD_ADDR + KERNEL_HEAD_SECTORS * 512
    call bios_read_lba
    jc .disk_fail
.kernel_loaded:

    ; Enable Fast A20 gate
    in al, 0x92
    or al, 2
    out 0x92, al

    call setup_page_tables

    PRINT16 msg_enter

    cli
    lgdt [gdt_stage2.ptr]

    ; Enter 32-bit Protected Mode first (CR0.PE = 1)
    mov eax, cr0
    or eax, 1
    mov cr0, eax

    jmp 0x18:pm32_entry

.e820_fail:
    PRINT16 msg_e820_err
    jmp .halt
.disk_fail:
    PRINT16 msg_disk_err
%ifdef BOOT_TEST_DEBUG_EXIT
    mov dx, 0xF4
    mov eax, 0x11
    out dx, eax
%endif
    jmp .halt
.size_fail:
    PRINT16 msg_size_err
    jmp .halt
.wrong_cpu:
    PRINT16 msg_cpu_err
.halt:
    cli
    hlt
    jmp .halt

detect_e820:
    mov di, BOOT_INFO_ADDR + boot_info.mmap
    xor ebx, ebx
    xor bp, bp
.next:
    mov eax, 0xE820
    mov edx, 0x534D4150
    mov ecx, 24
    int 0x15
    jc .done
    cmp eax, 0x534D4150
    jne .fail
    test ecx, ecx
    jz .skip
    add di, e820_entry_size
    inc bp
    cmp bp, 64
    jae .done
.skip:
    test ebx, ebx
    jnz .next
.done:
    test bp, bp
    jz .fail
    mov [BOOT_INFO_ADDR + boot_info.mmap_count], bp
    clc
    ret
.fail:
    stc
    ret

; Carry set if this CPU cannot run the kernel: one of 64 bits needs long mode; one of 32
; needs PAE paging and its bit for pages that are not executable, and the instructions
; that save the floating-point registers, SSE's among them.
check_cpu:
%if X86_BITS == 32
    mov eax, 1
    cpuid
    and edx, CPU_PAE | CPU_MSR | CPU_FXSR | CPU_SSE
    cmp edx, CPU_PAE | CPU_MSR | CPU_FXSR | CPU_SSE
    jne .no
%endif
    mov eax, 0x80000000
    cpuid
    cmp eax, 0x80000001
    jb .no
    mov eax, 0x80000001
    cpuid
%if X86_BITS == 32
    test edx, CPU_NX
%else
    test edx, CPU_LONG_MODE
%endif
    jz .no
    clc
    ret
.no:
    stc
    ret

; The first gigabyte at its own addresses, in pages of 2 MiB. In 32-bit mode the root is
; the table of four entries, which hold no permissions, and the kernel's other two
; gigabytes, the third and the fourth, get a directory each with nothing in it: the CPU
; reads the root's entries once, so none can be added later (x86_32/mmu.c).
setup_page_tables:
%if X86_BITS == 32
    mov edi, PDPT_ADDR
    xor eax, eax
    mov ecx, (4 * 4096) / 4
    rep stosd

    mov dword [PDPT_ADDR], PD_ADDR | 0x01
    mov dword [PDPT_ADDR + 2 * 8], PD_THIRD_ADDR | 0x01
    mov dword [PDPT_ADDR + 3 * 8], PD_FOURTH_ADDR | 0x01
%else
    mov edi, PML4_ADDR
    xor eax, eax
    mov ecx, (3 * 4096) / 4
    rep stosd

    mov dword [PML4_ADDR], PDPT_ADDR | 0x03
    mov dword [PDPT_ADDR], PD_ADDR | 0x03
%endif

    mov edi, PD_ADDR
    mov eax, 0x00000083
    mov ecx, 512
.map_pd:
    mov [edi], eax
    add eax, 0x00200000
    add edi, 8
    loop .map_pd
    ret

%include "bios_io.inc"

[BITS 32]
pm32_entry:
    mov ax, 0x20
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    ; Enable PAE (CR4 bit 5)
    mov eax, cr4
    or eax, (1 << 5)
    mov cr4, eax

%if X86_BITS == 32
    mov eax, PDPT_ADDR
    mov cr3, eax

    ; Enable Paging (CR0.PG = bit 31)
    mov eax, cr0
    or eax, (1 << 31)
    mov cr0, eax

    cld
    mov esp, 0x90000

    ; Copy loaded kernel from 0x10000 to 0x100000
    mov esi, KERNEL_LOAD_ADDR
    mov edi, KERNEL_ENTRY
    mov ecx, [kernel_sectors]
    shl ecx, 7                  ; sectors * 512 / 4
    rep movsd

    ; kmain(info), with the stack at a multiple of 16 before the call
    sub esp, 12
    push dword BOOT_INFO_ADDR
    mov eax, KERNEL_ENTRY
    call eax

.halt32:
    cli
    hlt
    jmp .halt32
%else
    ; Load PML4 physical base into CR3
    mov eax, PML4_ADDR
    mov cr3, eax

    ; Enable Long Mode (IA32_EFER.LME = bit 8)
    mov ecx, 0xC0000080
    rdmsr
    or eax, (1 << 8)
    wrmsr

    ; Enable Paging (CR0.PG = bit 31)
    mov eax, cr0
    or eax, (1 << 31)
    mov cr0, eax

    jmp 0x08:long_mode_entry

[BITS 64]
long_mode_entry:
    cld
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov rsp, 0x90000

    ; Copy loaded kernel from 0x10000 to 0x100000
    mov rsi, KERNEL_LOAD_ADDR
    mov rdi, KERNEL_ENTRY
    mov ecx, [abs kernel_sectors]
    shl ecx, 6                  ; sectors * 512 / 8
    rep movsq

    mov rdi, BOOT_INFO_ADDR
    mov rax, KERNEL_ENTRY
    call rax

.halt64:
    cli
    hlt
    jmp .halt64
%endif

align 8
gdt_stage2:
    dq 0x0000000000000000       ; 0x00: Null
    dq 0x00AF9A000000FFFF       ; 0x08: 64-bit Kernel Code (CODE_SEG)
    dq 0x00CF92000000FFFF       ; 0x10: 64-bit Kernel Data (DATA_SEG)
    dq 0x00CF9A000000FFFF       ; 0x18: 32-bit Temp Protected Code
    dq 0x00CF92000000FFFF       ; 0x20: 32-bit Temp Protected Data
.ptr:
    dw $ - gdt_stage2 - 1
    dd gdt_stage2

%if X86_BITS == 32
msg_s2:       db "Stage 2: Detecting memory & CPU...", 13, 10, 0
msg_enter:    db "Stage 2: Entering 32-bit Protected Mode...", 13, 10, 0
%else
msg_s2:       db "Stage 2: Detecting memory & Long Mode...", 13, 10, 0
msg_enter:    db "Stage 2: Entering 64-bit Long Mode...", 13, 10, 0
%endif
msg_e820_err: db "Stage 2: E820 memory map failed!", 13, 10, 0
msg_disk_err: db "Stage 2: Disk read failed!", 13, 10, 0
msg_size_err: db "Stage 2: Invalid kernel size or insufficient low memory!", 13, 10, 0
%if X86_BITS == 32
msg_cpu_err:  db "Stage 2: CPU lacks PAE, NX or SSE!", 13, 10, 0
%else
msg_cpu_err:  db "Stage 2: 64-bit Long Mode not supported!", 13, 10, 0
%endif
times (STAGE2_SECTORS * 512) - ($ - $$) db 0
