#ifndef _ARCH_X86_COMMON_AHCI_DMA_H_
#define _ARCH_X86_COMMON_AHCI_DMA_H_

#include <stdbool.h>
#include <stdint.h>

#define AHCI_IRQ_VECTOR 43

/* The caller has validated BAR5 and the controller's implemented-port mask. */
bool ahci_attach_controller(uint16_t bdf, uint32_t bar, uint32_t ports);
void ahci_irq_handler(void);

#ifdef EXO_AHCI_MSI_TEST
#define AHCI_MSI_TEST_VECTOR AHCI_IRQ_VECTOR
bool ahci_msi_test_start(void);
void ahci_msi_test_irq(void);
#endif

#endif
