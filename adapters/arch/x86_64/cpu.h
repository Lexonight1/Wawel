#ifndef _ARCH_X86_64_CPU_H_
#define _ARCH_X86_64_CPU_H_

#include <stdint.h>
#include <stdbool.h>

#include "user_access_arch.h" /* CR4_SMAP */

#define CR4_SMEP (1ULL << 20)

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

#endif /* !_ARCH_X86_64_CPU_H_ */
