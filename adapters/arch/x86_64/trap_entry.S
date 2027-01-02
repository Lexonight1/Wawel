[BITS 64]

; gdt.h
CPU_DATA equ 0x38

extern trap_dispatch
extern trap_complete
extern arch_cpu_idle_stack_top

%macro ISR_NOERR 1
global isr%1
isr%1:
    push 0                  ; Dummy error code
    push %1                 ; Vector number
    jmp trap_common
%endmacro

%macro ISR_ERR 1
global isr%1
isr%1:
    push %1                 ; Vector number (CPU already pushed error code)
    jmp trap_common
%endmacro

; Standard x86_64 CPU exception vectors 0..31
ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR   8
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13
ISR_ERR   14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR   21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR   29
ISR_ERR   30
ISR_NOERR 31

; Hardware IRQs & Syscalls
ISR_NOERR 32                ; Vector 32: PIT Timer IRQ 0
ISR_NOERR 33                ; Vector 33: PS/2 Keyboard IRQ 1
ISR_NOERR 43                ; Vector 43: AHCI MSI test
ISR_NOERR 240               ; Vector 0xF0: SMP reschedule IPI
ISR_NOERR 241               ; Vector 0xF1: per-core mailbox IPI
ISR_NOERR 128               ; Vector 0x80: Exokernel Hypercall Gate

trap_common:
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15

    ; What the task may have left behind that the kernel's own code would trip over. Its
    ; flags: the direction string instructions go in, and AC, which opens the user-access
    ; window. And GS, which any program may load, and where a CPU finds its own number.
    push 2                  ; every flag clear (bit 1 is always set)
    popfq
    mov eax, CPU_DATA
    mov gs, eax

    mov r12, [rsp + 120]
    mov rdi, rsp
    call trap_dispatch
    cmp r12, 0xF1
    je .unlocked
    test rax, rax
    jz .idle

    ; Release the old task only after moving off its kernel stack.
    mov rsp, rax
    call trap_complete
    jmp trap_restore

.idle:
    call arch_cpu_idle_stack_top
    mov rsp, rax
    call trap_complete
.idle_loop:
    sti
    hlt
    jmp .idle_loop

.unlocked:
    mov rsp, rax

trap_restore:
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax

    add rsp, 16
    iretq

global resume_trapframe
resume_trapframe:
    mov rsp, rdi
    jmp trap_restore

global arch_enter_idle
arch_enter_idle:
    mov rsp, rdi
.idle:
    sti
    hlt
    jmp .idle

section .rodata
global isr_stub_table
isr_stub_table:
%assign i 0
%rep 32
    dq isr%+i
%assign i i+1
%endrep

