#ifndef _ARCH_X86_COMMON_CPU_H_
#define _ARCH_X86_COMMON_CPU_H_

#include <stdint.h>
#include <stdbool.h>

#include "user_access_arch.h" /* CR4_SMAP */

#define CR4_OSFXSR     (1ULL << 9)  /* SSE instructions, and FXSAVE keeps their registers */
#define CR4_OSXMMEXCPT (1ULL << 10) /* an unmasked SSE exception is #XM, not an invalid opcode */
#define CR4_OSXSAVE    (1ULL << 18) /* XSAVE, and with it AVX */
#define CR4_SMEP       (1ULL << 20)

#define CR0_MP (1ULL << 1)  /* WAIT is refused with the registers off, as the others are */
#define CR0_EM (1ULL << 2)  /* no x87: it is to be emulated */
#define CR0_NE (1ULL << 5)  /* an unmasked x87 exception is #MF, not an interrupt */
#define CR0_WP (1ULL << 16) /* the kernel too is held to read-only pages */
#define CR0_AM (1ULL << 18) /* alignment checks, where a program asks for them */

struct cpu_info {
    char     vendor[13];
    char     brand[49];
    uint32_t max_basic_leaf;
    uint32_t max_ext_leaf;
    bool     has_lm;
    bool     has_nx;
    bool     has_apic;
    bool     has_smep;
    bool     has_smap;
};

void cpu_init_ap(void);
uint64_t cpu_read_msr(uint32_t msr);
void cpu_write_msr(uint32_t msr, uint64_t value);

void cpu_detect(struct cpu_info *info);
void cpu_print_info(const struct cpu_info *info);

/* Enable CR4.SMEP and CR4.SMAP if supported by CPUID */
void cpu_enable_protections(const struct cpu_info *info);

#endif /* !_ARCH_X86_COMMON_CPU_H_ */
