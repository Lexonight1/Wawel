[BITS 16]
DEFAULT ABS
section .rodata
global ap_trampoline_start
global ap_trampoline_end

; Mailbox at fixed physical address 0x8F00:
;   [0x8F00] uint64_t stack_top
;   [0x8F08] uint64_t entry_fn
;   [0x8F10] uint64_t pml4_phys
;   [0x8F18] uint32_t cpu_idx

ap_trampoline_start:
    cli
    cld
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax

    ; Load temporary 32-bit GDT at 0x8000 + (ap_gdt - ap_trampoline_start)
    lgdt [0x8000 + (ap_gdt_ptr - ap_trampoline_start)]

    mov eax, cr0
    or eax, 1               ; CR0.PE = 1
    mov cr0, eax

    jmp dword 0x08:(0x8000 + (ap_pm32 - ap_trampoline_start))

[BITS 32]
ap_pm32:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    ; Enable PAE (CR4.PAE = bit 5)
    mov eax, cr4
    or eax, (1 << 5)
    mov cr4, eax

    ; Load PML4 physical address from mailbox [0x8F10]
    mov eax, [0x8F10]
    mov cr3, eax

    ; Enable Long Mode and NX paging (IA32_EFER.LME = bit 8, NXE = bit 11)
    mov ecx, 0xC0000080
    rdmsr
    or eax, (1 << 8) | (1 << 11)
    wrmsr

    ; Enable Paging (CR0.PG = bit 31)
    mov eax, cr0
    or eax, (1 << 31)
    mov cr0, eax

    jmp 0x18:(0x8000 + (ap_lm64 - ap_trampoline_start))

[BITS 64]
ap_lm64:
    mov ax, 0x20
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    mov rsp, [0x8F00]       ; Per-CPU kernel stack top
    mov edi, [0x8F18]       ; Arg1: uint32_t cpu_idx
    mov rax, [0x8F08]       ; Target C entry: ap_entry_c
    call rax

.hang:
    cli
    hlt
    jmp .hang

align 8
ap_gdt:
    dq 0x0000000000000000   ; 0x00: Null
    dq 0x00CF9A000000FFFF   ; 0x08: 32-bit Code
    dq 0x00CF92000000FFFF   ; 0x10: 32-bit Data
    dq 0x00AF9A000000FFFF   ; 0x18: 64-bit Code
    dq 0x00CF92000000FFFF   ; 0x20: 64-bit Data
ap_gdt_end:

ap_gdt_ptr:
    dw ap_gdt_end - ap_gdt - 1
    dd 0x8000 + (ap_gdt - ap_trampoline_start)

ap_trampoline_end:
