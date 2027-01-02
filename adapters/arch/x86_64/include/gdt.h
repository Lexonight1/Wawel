#ifndef _ARCH_X86_64_GDT_H_
#define _ARCH_X86_64_GDT_H_

#include <stdint.h>

#define GDT_KERNEL_CODE 0x08
#define GDT_KERNEL_DATA 0x10
#define GDT_USER_CODE   0x18
#define GDT_USER_DATA   0x20
#define GDT_TSS         0x28
/* This CPU's own data, for the kernel alone: trap_entry.S loads GS with it. */
#define GDT_CPU_DATA    0x38

/* User selectors include RPL = 3 */
#define USER_CS (GDT_USER_CODE | 3)
#define USER_DS (GDT_USER_DATA | 3)

struct __attribute__((packed)) tss64 {
    uint32_t reserved0;
    uint64_t rsp0;       /* Kernel stack pointer loaded on Ring 3 -> Ring 0 trap */
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist[7];
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iopb_offset;
};

void gdt_init(uint64_t kernel_rsp0);
void gdt_init_cpu(uint32_t cpu_idx, uint64_t kernel_rsp0);
void tss_set_rsp0(uint64_t rsp0);
void tss_set_rsp0_cpu(uint32_t cpu_idx, uint64_t rsp0);

/* Assembly helper in trap_entry.S: drops to Ring 3 via iretq */
void enter_user_mode(uint64_t user_rip, uint64_t user_rsp);

#endif /* !_ARCH_X86_64_GDT_H_ */
