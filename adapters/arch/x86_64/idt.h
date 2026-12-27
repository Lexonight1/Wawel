#ifndef _ARCH_X86_64_IDT_H_
#define _ARCH_X86_64_IDT_H_

#include <stddef.h>
#include <stdint.h>
#include "syscall_frame_arch.h"

struct __attribute__((packed)) idt_entry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t  ist;
    uint8_t  type_attr;
    uint16_t offset_mid;
    uint32_t offset_high;
    uint32_t zero;
};

struct __attribute__((packed)) idtr {
    uint16_t limit;
    uint64_t base;
};

struct trapframe {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t vector, err_code;
    uint64_t rip, cs, rflags, rsp, ss;
};

/* syscall_frame_arch.h reaches these registers by slot, without the struct. */
#define X86_FRAME_SLOT_IS(slot, field) \
    _Static_assert(offsetof(struct trapframe, field) == (slot) * sizeof(uint64_t), #field)
X86_FRAME_SLOT_IS(X86_FRAME_R10, r10);
X86_FRAME_SLOT_IS(X86_FRAME_R9, r9);
X86_FRAME_SLOT_IS(X86_FRAME_R8, r8);
X86_FRAME_SLOT_IS(X86_FRAME_RDI, rdi);
X86_FRAME_SLOT_IS(X86_FRAME_RSI, rsi);
X86_FRAME_SLOT_IS(X86_FRAME_RDX, rdx);
X86_FRAME_SLOT_IS(X86_FRAME_RAX, rax);
/* Unmapped kernel-half address the EXO_KERNEL_FAULT_TEST build writes to. */
#define EXO_KERNEL_FAULT_TEST_ADDR 0xFFFF900000000000ULL
void idt_load_ap(void);

void idt_init(void);
uint64_t trap_dispatch(struct trapframe *tf);

#endif /* !_ARCH_X86_64_IDT_H_ */
