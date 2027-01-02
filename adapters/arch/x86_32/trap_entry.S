; Traps of a PC in 32-bit mode: from the CPU to trap_dispatch() and back to whatever runs
; next. idt.h has the frame this builds, struct trapframe.
[BITS 32]

extern trap_dispatch
extern trap_complete
extern arch_cpu_idle_stack_top

; gdt.h
USER_DATA   equ 0x20 | 3
CPU_DATA    equ 0x30
; struct trapframe: what lies below the general registers, and where the vector is
CALL_BYTES  equ 4 * 8 + 4
VECTOR      equ CALL_BYTES + 8 * 4

%macro ISR_NOERR 1
isr%1:
global isr%1
    push dword 0            ; no error code
    push dword %1
    jmp trap_common
%endmacro

%macro ISR_ERR 1
isr%1:
global isr%1
    push dword %1           ; the CPU has pushed the error code
    jmp trap_common
%endmacro

section .text

; The CPU's exceptions, 0 to 31; those with an error code are 8, 10 to 14, 17, 21, 29, 30.
%assign i 0
%rep 32
%if i == 8 || (i >= 10 && i <= 14) || i == 17 || i == 21 || i == 29 || i == 30
    ISR_ERR i
%else
    ISR_NOERR i
%endif
%assign i i+1
%endrep

ISR_NOERR 32                ; the PIT's tick, IRQ 0
ISR_NOERR 33                ; the PS/2 keyboard, IRQ 1
ISR_NOERR 43                ; the boot disk's MSI
ISR_NOERR 240               ; another CPU asks this one to reschedule
ISR_NOERR 241               ; another CPU has left a mailbox message
ISR_NOERR 128               ; a syscall

trap_common:
    pusha
    push dword 0            ; results: none to give
    sub esp, 4 * 8          ; values: read for a syscall alone

    ; What the task may have left behind that the kernel's own code would trip over. Its
    ; flags: the direction string instructions go in, and AC, which opens the user-access
    ; window. Its segment registers: DS and ES must reach all memory, and GS is where a CPU
    ; finds its own number. None of them is the task's to keep.
    push dword 2            ; every flag clear (bit 1 is always set)
    popfd
    mov ax, USER_DATA
    mov ds, ax
    mov es, ax
    xor eax, eax
    mov fs, ax
    mov ax, CPU_DATA
    mov gs, ax

    mov esi, [esp + VECTOR]
    mov eax, esp
    and esp, -16            ; as a C function expects it at a call
    sub esp, 12
    push eax
    call trap_dispatch
    cmp esi, 0xF1
    je .unlocked
    test eax, eax
    jz .idle

    ; Release the old task only after moving off its kernel stack.
    mov esi, eax
    mov esp, eax
    and esp, -16
    call trap_complete
    mov esp, esi
    jmp trap_restore

.idle:
    call arch_cpu_idle_stack_top
    mov esp, eax
    call trap_complete
.idle_loop:
    sti
    hlt
    jmp .idle_loop

.unlocked:
    mov esp, eax

; The stack pointer is at a frame. Back in user mode DS and ES are what they are here, and
; the CPU empties GS, whose segment is the kernel's.
trap_restore:
    add esp, CALL_BYTES
    popa
    add esp, 8              ; the vector and the error code
    iretd

; void resume_trapframe(uint64_t frame)
global resume_trapframe
resume_trapframe:
    mov esp, [esp + 4]
    jmp trap_restore

; void arch_enter_idle(uint64_t stack_top)
global arch_enter_idle
arch_enter_idle:
    mov esp, [esp + 4]
.idle:
    sti
    hlt
    jmp .idle

section .rodata
global isr_stub_table
isr_stub_table:
%assign i 0
%rep 32
    dd isr%+i
%assign i i+1
%endrep
