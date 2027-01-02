#ifndef _ARCH_X86_COMMON_PCI_H_
#define _ARCH_X86_COMMON_PCI_H_

#include <stdint.h>
#include <stdbool.h>

/* BDF is bus:device:function packed as bus << 8 | device << 3 | function. */
uint32_t pci_config_read32(uint16_t bdf, uint8_t offset);
bool pci_find_capability(uint16_t bdf, uint8_t id, uint8_t *offset);
/* Caller must install the interrupt handler and keep the device interrupt-masked. */
bool pci_enable_msi(uint16_t bdf, uint8_t capability, uint8_t apic_id, uint8_t vector);
bool pci_enable_memory(uint16_t bdf);
bool pci_enable_bus_master(uint16_t bdf);

#endif
