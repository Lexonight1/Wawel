[BITS 64]
[ORG 0x100000]

    cmp dword [rdi], 0x324F5845
    jne failure
    cmp qword [rdi + 16], ((TEST_BYTES + 511) / 512) * 512
    jne failure
    mov rax, 0x0706050403020100
    cmp qword [rdi + 1560], rax
    jne failure
    mov rax, 0x0F0E0D0C0B0A0908
    cmp qword [rdi + 1568], rax
    jne failure
    mov rax, 0x1716151413121110
    cmp qword [rdi + 1576], rax
    jne failure
    mov rax, 0x1F1E1D1C1B1A1918
    cmp qword [rdi + 1584], rax
    jne failure
    mov rdi, 0x100000 + 512
    mov rcx, TEST_BYTES - 512
    test rcx, rcx
    jz check_padding
    mov al, 0xA5
    repe scasb
    jne failure
check_padding:
    mov rcx, ((TEST_BYTES + 511) / 512) * 512 - TEST_BYTES
    test rcx, rcx
    jz success
    xor eax, eax
    repe scasb
    jne failure
success:
    mov dx, 0xF4
    mov eax, 0x10
    out dx, eax
    jmp $
failure:
    mov dx, 0xF4
    mov eax, 0x11
    out dx, eax
    jmp $

times 512 - ($ - $$) db 0
times TEST_BYTES - ($ - $$) db 0xA5
