#ifndef _ARCH_X86_COMMON_LAPIC_H_
#define _ARCH_X86_COMMON_LAPIC_H_

#include <stdbool.h>
#include <stdint.h>

/* Interrupt vectors of the two inter-processor interrupts (enum exo_ipi in smp.h).
 * trap_entry.S declares the stubs isr240 and isr241 for them. */
#define LAPIC_VECTOR_RESCHEDULE 0xF0U
#define LAPIC_VECTOR_MAILBOX    0xF1U

/* Tell the local APIC the interrupt being handled is done. */
void lapic_eoi(void);
/* The boot CPU's APIC ID, the destination of an MSI; false without a usable local APIC. */
bool lapic_bsp_id(uint8_t *id);

#endif /* !_ARCH_X86_COMMON_LAPIC_H_ */
