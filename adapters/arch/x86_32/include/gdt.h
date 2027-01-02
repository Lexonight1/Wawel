#ifndef _ARCH_X86_32_GDT_H_
#define _ARCH_X86_32_GDT_H_

#include <stdint.h>

#define GDT_KERNEL_CODE 0x08
#define GDT_KERNEL_DATA 0x10
#define GDT_USER_CODE   0x18
#define GDT_USER_DATA   0x20
#define GDT_TSS         0x28
#define GDT_CPU_DATA    0x30 /* this CPU's own data, for GS in the kernel */

/* User selectors include RPL = 3 */
#define USER_CS (GDT_USER_CODE | 3)
#define USER_DS (GDT_USER_DATA | 3)

/* The task-state segment (Intel SDM, volume 3, "32-Bit Task-State Segment"). The kernel
 * switches tasks itself: what the CPU reads here is only the stack for a trap from user
 * mode, and that no port is open to it. */
struct __attribute__((packed)) tss32 {
    uint32_t link;
    uint32_t esp0;
    uint32_t ss0;
    uint32_t unused[22];
    uint16_t trap;
    uint16_t iopb_offset;
};
_Static_assert(sizeof(struct tss32) == 104, "the 32-bit task-state segment");

void gdt_init(uint64_t kernel_stack_top);
void gdt_init_cpu(uint32_t cpu_idx, uint64_t kernel_stack_top);

/* The stack this CPU takes its next trap from user mode on. */
void tss_set_kernel_stack(uint64_t kernel_stack_top);

#endif /* !_ARCH_X86_32_GDT_H_ */
