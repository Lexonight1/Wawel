#ifndef _ARCH_X86_32_IDT_H_
#define _ARCH_X86_32_IDT_H_

#include <stddef.h>
#include <stdint.h>
#include "inbound/trap_policy.h"
#include "syscall_frame_arch.h"

struct __attribute__((packed)) idt_entry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t  zero;
    uint8_t  type_attr;
    uint16_t offset_high;
};

static inline void idt_entry_set(struct idt_entry *gate, uint64_t handler, uint16_t selector,
                                 uint8_t type_attr) {
    *gate = (struct idt_entry){
        .offset_low = (uint16_t)handler,
        .selector = selector,
        .type_attr = type_attr,
        .offset_high = (uint16_t)(handler >> 16),
    };
}

struct __attribute__((packed)) idtr {
    uint16_t limit;
    uint32_t base;
};

/* What trap_entry.S leaves on the kernel stack, from the lowest address up. A trap taken
 * in the kernel itself has no esp and ss: the CPU stores them only when it changes
 * stacks. */
struct trapframe {
    uint32_t values[8];  /* a syscall's four arguments, then its further results, the low half
                            of each first (syscall_block.c): words, as syscall_frame_arch.h
                            reads and writes the whole frame */
    uint32_t results;    /* which of values[1..3] the task is still to be given, a bit each */
    uint32_t edi, esi, ebp, kernel_esp, ebx, edx, ecx, eax;
    uint32_t vector, err_code;
    uint32_t eip, cs, eflags, esp, ss;
};
_Static_assert(offsetof(struct trapframe, vector) == 68 && sizeof(struct trapframe) == 96,
               "trap_entry.S builds this frame");

/* syscall_frame_arch.h reaches these by slot, without the struct. */
#define X86_FRAME_SLOT_IS(slot, field) \
    _Static_assert(offsetof(struct trapframe, field) == (slot) * sizeof(uint32_t), #field)
X86_FRAME_SLOT_IS(X86_FRAME_VALUES, values);
X86_FRAME_SLOT_IS(X86_FRAME_RESULTS, results);
X86_FRAME_SLOT_IS(X86_FRAME_EDX, edx);
X86_FRAME_SLOT_IS(X86_FRAME_EAX, eax);

static inline uint64_t trap_pc(const struct trapframe *tf) {
    return tf->eip;
}

/* A syscall's arguments lie in the task's memory, and so do its further results: the
 * first function fetches the ones before the call, the second leaves the others there
 * before the task runs again (syscall_block.c). */
bool trap_syscall_arguments(struct trapframe *tf, struct exo_fault *fault);
uint64_t trap_syscall_results(uint64_t frame);

void idt_load_ap(void);
void idt_init(void);
uint64_t trap_dispatch(struct trapframe *tf);

#endif /* !_ARCH_X86_32_IDT_H_ */
