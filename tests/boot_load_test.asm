; A kernel that checks how it was loaded: what boot_info says, its own bytes to the last,
; and zeros to the end of its last sector. It answers through QEMU's debug exit device.
; X86_BITS says in which CPU mode the boot loader enters it.
[ORG 0x100000]
%if X86_BITS == 32
[BITS 32]
%define INFO ebx
    mov ebx, [esp + 4]          ; kmain(info), the argument on the stack
    mov eax, esp
    and eax, 15
    cmp eax, 12                 ; a multiple of 16 before the call pushed its return address
    jne failure
    mov eax, cr0
    and eax, 0x80000001
    cmp eax, 0x80000001         ; paging and protection are on
    jne failure
%else
[BITS 64]
%define INFO rbx
    mov rbx, rdi
%endif

; A 64-bit number in boot_info is this one, or the test has failed
%macro REQUIRE64 2
    cmp dword [INFO + %1], (%2) & 0xFFFFFFFF
    jne failure
    cmp dword [INFO + %1 + 4], (%2) >> 32
    jne failure
%endmacro

    cmp dword [INFO], 0x324F5845
    jne failure
    REQUIRE64 16, ((TEST_BYTES + 511) / 512) * 512
    REQUIRE64 1560, 0x0706050403020100
    REQUIRE64 1568, 0x0F0E0D0C0B0A0908
    REQUIRE64 1576, 0x1716151413121110
    REQUIRE64 1584, 0x1F1E1D1C1B1A1918

    cld
    mov edi, 0x100000 + 512
    mov ecx, TEST_BYTES - 512
    test ecx, ecx
    jz check_padding
    mov al, 0xA5
    repe scasb
    jne failure
check_padding:
    mov ecx, ((TEST_BYTES + 511) / 512) * 512 - TEST_BYTES
    test ecx, ecx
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
