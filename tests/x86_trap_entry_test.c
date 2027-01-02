/* Host test of the PC's trap entry (trap_entry.S), the object the kernel is linked with, in
 * both CPU modes. A "task" of this program enters it as an interrupt would, with every
 * flag and segment register it may change set against the kernel, and a stand-in for
 * trap_dispatch() looks at what the kernel's C code would find: its flags, GS, and the
 * frame. Then the entry's own way back returns to the task, whose registers must be its own.
 *
 * Loading GS with the kernel's descriptor is the one thing a program may not do. The host
 * may refuse it with a signal, whose handler notes which selector it was and steps over the
 * instruction; if the host has a descriptor there that a program may use, GS says so. */
#define _GNU_SOURCE
#include <assert.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <ucontext.h>
#include "gdt.h"
#include "idt.h"

#define FLAG_DF 0x400U
#define FLAG_AC 0x40000U

/* The registers a task has before and after a trap, in the order the code below uses. */
#ifdef __x86_64__
enum { REGISTERS = 15 };
#else
enum { REGISTERS = 7 }; /* eax, ebx, ecx, edx, esi, edi, ebp */
#endif
uintptr_t before[REGISTERS], after[REGISTERS], flags_after, stack_before;
uintptr_t kernel_flags, kernel_gs, kernel_ds, kernel_es, kernel_fs, entry_stub, error_code;
uintptr_t host_gs, host_fs, host_ds, hostile_gs;
void trap_from_task(void);

#ifdef __x86_64__
__asm__ (
"    .pushsection .text\n"
/* The kernel's side: note the state, then run the C half on this stack. */
"    .globl trap_dispatch\n"
"trap_dispatch:\n"
"    pushfq\n popq kernel_flags(%rip)\n"
"    movl %gs, %eax\n movq %rax, kernel_gs(%rip)\n"
"    pushq $2\n popfq\n"
"    jmp dispatch\n"
"    .globl trap_from_task\n"
"trap_from_task:\n"
"    pushq %rbx\n pushq %rbp\n pushq %r12\n pushq %r13\n pushq %r14\n pushq %r15\n"
"    movq %rsp, stack_before(%rip)\n"
"    andq $-16, %rsp\n" /* as the CPU does before it pushes */
"    movl %ss, %eax\n pushq %rax\n pushq stack_before(%rip)\n"
"    pushfq\n orq $0x40400, (%rsp)\n"
"    movl %cs, %eax\n pushq %rax\n"
"    leaq 1f(%rip), %rax\n pushq %rax\n"
"    movq error_code(%rip), %rax\n testq %rax, %rax\n jz 2f\n pushq %rax\n"
"2:  movl hostile_gs(%rip), %eax\n movl %eax, %gs\n"
"    movq before+8(%rip), %rbx\n movq before+16(%rip), %rcx\n movq before+24(%rip), %rdx\n"
"    movq before+32(%rip), %rsi\n movq before+40(%rip), %rdi\n movq before+48(%rip), %rbp\n"
"    movq before+56(%rip), %r8\n movq before+64(%rip), %r9\n movq before+72(%rip), %r10\n"
"    movq before+80(%rip), %r11\n movq before+88(%rip), %r12\n movq before+96(%rip), %r13\n"
"    movq before+104(%rip), %r14\n movq before+112(%rip), %r15\n"
"    pushfq\n orq $0x40400, (%rsp)\n popfq\n"
"    movq before(%rip), %rax\n"
"    jmp *entry_stub(%rip)\n"
"1:  movq %rax, after(%rip)\n"
"    movq %rbx, after+8(%rip)\n movq %rcx, after+16(%rip)\n movq %rdx, after+24(%rip)\n"
"    movq %rsi, after+32(%rip)\n movq %rdi, after+40(%rip)\n movq %rbp, after+48(%rip)\n"
"    movq %r8, after+56(%rip)\n movq %r9, after+64(%rip)\n movq %r10, after+72(%rip)\n"
"    movq %r11, after+80(%rip)\n movq %r12, after+88(%rip)\n movq %r13, after+96(%rip)\n"
"    movq %r14, after+104(%rip)\n movq %r15, after+112(%rip)\n"
"    pushfq\n popq flags_after(%rip)\n"
"    pushq $2\n popfq\n"
"    movl host_gs(%rip), %eax\n movl %eax, %gs\n"
"    popq %r15\n popq %r14\n popq %r13\n popq %r12\n popq %rbp\n popq %rbx\n"
"    ret\n"
"    .popsection\n");
#else
__asm__ (
"    .pushsection .text\n"
"    .globl trap_dispatch\n"
"trap_dispatch:\n"
"    pushfl\n popl %ss:kernel_flags\n"
"    movl %gs, %eax\n movl %eax, %ss:kernel_gs\n"
"    movl %fs, %eax\n movl %eax, %ss:kernel_fs\n"
"    movl %ds, %eax\n movl %eax, %ss:kernel_ds\n"
"    movl %es, %eax\n movl %eax, %ss:kernel_es\n"
"    movl %ss, %eax\n movl %eax, %ds\n movl %eax, %es\n"
"    movl host_gs, %eax\n movl %eax, %gs\n"
"    movl host_fs, %eax\n movl %eax, %fs\n"
"    pushl $2\n popfl\n"
"    jmp dispatch\n"
"    .globl trap_from_task\n"
"trap_from_task:\n"
"    pushl %ebx\n pushl %ebp\n pushl %esi\n pushl %edi\n"
"    movl %esp, stack_before\n"
"    movl %ss, %eax\n pushl %eax\n pushl stack_before\n"
"    pushfl\n orl $0x40400, (%esp)\n"
"    movl %cs, %eax\n pushl %eax\n"
"    pushl $1f\n"
"    movl error_code, %eax\n testl %eax, %eax\n jz 2f\n pushl %eax\n"
"2:  movl hostile_gs, %eax\n movl %eax, %gs\n movl %eax, %fs\n"
"    movl before+4, %ebx\n movl before+8, %ecx\n movl before+12, %edx\n"
"    movl before+16, %esi\n movl before+20, %edi\n movl before+24, %ebp\n"
"    pushfl\n orl $0x40400, (%esp)\n popfl\n"
"    movl before, %eax\n"
"    pushl entry_stub\n"
"    pushl %eax\n xorl %eax, %eax\n movl %eax, %es\n movl %eax, %ds\n popl %eax\n" /* empty too */
"    ret\n"
/* In this mode a return that stays in user mode leaves the stack pointer alone, and the
 * frame's last two words where they are. */
"1:  movl %ss:stack_before, %esp\n"
"    pushl %eax\n movl %ss, %eax\n movl %eax, %ds\n movl %eax, %es\n popl %eax\n"
"    movl %eax, after\n"
"    movl %ebx, after+4\n movl %ecx, after+8\n movl %edx, after+12\n"
"    movl %esi, after+16\n movl %edi, after+20\n movl %ebp, after+24\n"
"    pushfl\n popl flags_after\n"
"    pushl $2\n popfl\n"
"    movl host_gs, %eax\n movl %eax, %gs\n"
"    movl host_fs, %eax\n movl %eax, %fs\n"
"    popl %edi\n popl %esi\n popl %ebp\n popl %ebx\n"
"    ret\n"
"    .popsection\n");
#endif

extern void isr128(void), isr240(void), isr241(void);
extern uintptr_t isr_stub_table[32];

static int refused_selector, dispatched, completed;
static uint64_t vector;

/* "mov gs, ax" is 8E E8, in either mode and with either name for the register. */
static void segment_refused(int number, siginfo_t *info, void *context) {
    (void)number; (void)info;
    greg_t *registers = ((ucontext_t *)context)->uc_mcontext.gregs;
#ifdef __x86_64__
    enum { PC = REG_RIP, AX = REG_RAX };
#else
    enum { PC = REG_EIP, AX = REG_EAX };
#endif
    const uint8_t *code = (const uint8_t *)registers[PC];
    if (code[0] != 0x8E || code[1] != 0xE8) {
        signal(SIGSEGV, SIG_DFL); /* a real fault: let it be one */
        return;
    }
    refused_selector = (int)(registers[AX] & 0xFFFF);
    registers[PC] += 2;
}

/* What trap_dispatch() is called with: the C half, on the host's own segments again. */
uint64_t dispatch(struct trapframe *tf);
uint64_t dispatch(struct trapframe *tf) {
    dispatched++;
    assert(!(kernel_flags & (FLAG_DF | FLAG_AC)));
    assert((refused_selector ? (uintptr_t)refused_selector : kernel_gs) == GDT_CPU_DATA);
    assert(tf->vector == vector && tf->err_code == error_code);
    assert(((uintptr_t)__builtin_frame_address(0) + sizeof(uintptr_t) * 2) % 16 == 0);
#ifdef __x86_64__
    const uint64_t frame[] = {tf->rax, tf->rbx, tf->rcx, tf->rdx, tf->rsi, tf->rdi, tf->rbp, tf->r8,
                              tf->r9, tf->r10, tf->r11, tf->r12, tf->r13, tf->r14, tf->r15};
    assert(tf->rsp == stack_before && (tf->rflags & (FLAG_DF | FLAG_AC)) == (FLAG_DF | FLAG_AC));
    tf->rax ^= 1; /* a result */
#else
    const uint32_t frame[] = {tf->eax, tf->ebx, tf->ecx, tf->edx, tf->esi, tf->edi, tf->ebp};
    assert(tf->esp == stack_before && (tf->eflags & (FLAG_DF | FLAG_AC)) == (FLAG_DF | FLAG_AC));
    assert(kernel_ds == USER_DS && kernel_es == USER_DS && kernel_fs == 0);
    assert(!tf->results);
    tf->eax ^= 1;
#endif
    assert(sizeof(frame) == sizeof(before) && !memcmp(frame, before, sizeof(frame)));
    return (uintptr_t)tf;
}

void trap_complete(void);
void trap_complete(void) { completed++; }
uint64_t arch_cpu_idle_stack_top(void);
uint64_t arch_cpu_idle_stack_top(void) { assert(!"no trap here ends in the idle loop"); return 0; }

static void trap(uint64_t number, uintptr_t entry, uintptr_t code) {
    vector = number;
    entry_stub = entry;
    error_code = code;
    for (unsigned i = 0; i < REGISTERS; i++)
        before[i] = (uintptr_t)(0x9E3779B97F4A7C15ULL * (number * 31 + i + 1));
    memset(after, 0, sizeof(after));
    refused_selector = dispatched = completed = 0;
    trap_from_task();
    assert(dispatched == 1);
    assert(completed == (number != 241)); /* that one never took the kernel lock */
    assert(after[0] == (before[0] ^ 1));
    assert(!memcmp(after + 1, before + 1, sizeof(before) - sizeof(before[0])));
    assert((flags_after & (FLAG_DF | FLAG_AC)) == (FLAG_DF | FLAG_AC));
}

int main(void) {
    __asm__ ("movl %%gs, %k0\n movl %%fs, %k1\n movl %%ds, %k2" : "=r"(host_gs), "=r"(host_fs), "=r"(host_ds));
    struct sigaction action = {.sa_sigaction = segment_refused, .sa_flags = SA_SIGINFO};
    assert(!sigaction(SIGSEGV, &action, NULL));
    uintptr_t ss;
    __asm__ ("movl %%ss, %k0" : "=r"(ss));
    const uintptr_t selectors[] = {0, 3, ss};
    for (unsigned i = 0; i < 3; i++) {
        hostile_gs = selectors[i];
        trap(128, (uintptr_t)isr128, 0);
        trap(240, (uintptr_t)isr240, 0);
        trap(241, (uintptr_t)isr241, 0);
        trap(6, isr_stub_table[6], 0);
        trap(14, isr_stub_table[14], 0x16);
    }
    printf("PC trap entry tests passed (%u bits)\n", (unsigned)sizeof(void *) * 8);
    return 0;
}
