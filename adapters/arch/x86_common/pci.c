#include "pci.h"
#include "smp.h"

static exo_spinlock_t pci_config_lock = EXO_SPINLOCK_INIT;

uint32_t pci_config_read32(uint16_t bdf, uint8_t offset) {
#ifdef EXO_PCI_UNIT_TEST
    extern uint32_t pci_test_read32(uint16_t, uint8_t);
    return pci_test_read32(bdf, offset);
#else
    uint32_t address = 0x80000000U | ((uint32_t)bdf << 8) | offset;
    uint32_t value;
    uint64_t flags = exo_spin_lock_irqsave(&pci_config_lock);
    __asm__ volatile ("outl %0, %1" : : "a"(address), "Nd"((uint16_t)0xCF8) : "memory");
    __asm__ volatile ("inl %1, %0" : "=a"(value) : "Nd"((uint16_t)0xCFC) : "memory");
    exo_spin_unlock_irqrestore(&pci_config_lock, flags);
    return value;
#endif
}

bool pci_find_capability(uint16_t bdf, uint8_t id, uint8_t *offset) {
    if (!offset) return false;
    uint32_t status = pci_config_read32(bdf, 4);
    uint32_t header = pci_config_read32(bdf, 0x0c);
    if (status == UINT32_MAX || header == UINT32_MAX ||
        !(status & (1U << 20)) || ((header >> 16) & 0x7fU) > 1) return false;

    uint32_t pointer_reg = pci_config_read32(bdf, 0x34);
    if (pointer_reg == UINT32_MAX) return false;
    uint8_t pointer = (uint8_t)pointer_reg & 0xfcU;
    uint64_t visited = 0;
    while (pointer) {
        if (pointer < 0x40U) return false;
        uint64_t bit = 1ULL << ((pointer - 0x40U) / 4U);
        if (visited & bit) return false;
        visited |= bit;
        uint32_t capability = pci_config_read32(bdf, pointer);
        if (capability == UINT32_MAX) return false;
        if ((uint8_t)capability == id) {
            *offset = pointer;
            return true;
        }
        pointer = (uint8_t)(capability >> 8) & 0xfcU;
    }
    return false;
}

static uint32_t pci_read32_locked(uint16_t bdf, uint8_t offset) {
#ifdef EXO_PCI_UNIT_TEST
    extern uint32_t pci_test_read32(uint16_t, uint8_t);
    return pci_test_read32(bdf, offset);
#else
    uint32_t address = 0x80000000U | ((uint32_t)bdf << 8) | offset;
    uint32_t value;
    __asm__ volatile ("outl %0, %1" : : "a"(address), "Nd"((uint16_t)0xCF8) : "memory");
    __asm__ volatile ("inl %1, %0" : "=a"(value) : "Nd"((uint16_t)0xCFC));
    return value;
#endif
}

static void pci_write32_locked(uint16_t bdf, uint8_t offset, uint32_t value) {
#ifdef EXO_PCI_UNIT_TEST
    extern void pci_test_write32(uint16_t, uint8_t, uint32_t);
    pci_test_write32(bdf, offset, value);
#else
    uint32_t address = 0x80000000U | ((uint32_t)bdf << 8) | offset;
    __asm__ volatile ("outl %0, %1" : : "a"(address), "Nd"((uint16_t)0xCF8) : "memory");
    __asm__ volatile ("outl %0, %1" : : "a"(value), "Nd"((uint16_t)0xCFC) : "memory");
#endif
}

static void pci_write16_locked(uint16_t bdf, uint8_t offset, uint16_t value) {
#ifdef EXO_PCI_UNIT_TEST
    extern void pci_test_write16(uint16_t, uint8_t, uint16_t);
    pci_test_write16(bdf, offset, value);
#else
    uint32_t address = 0x80000000U | ((uint32_t)bdf << 8) | (offset & 0xfcU);
    uint16_t port = (uint16_t)(0xCFCU + (offset & 2U));
    __asm__ volatile ("outl %0, %1" : : "a"(address), "Nd"((uint16_t)0xCF8) : "memory");
    __asm__ volatile ("outw %0, %1" : : "a"(value), "Nd"(port) : "memory");
#endif
}

bool pci_enable_msi(uint16_t bdf, uint8_t capability, uint8_t apic_id, uint8_t vector) {
    uint8_t found;
    if (vector < 32 || vector == 255 ||
        !pci_find_capability(bdf, 5, &found) || found != capability) return false;

    uint64_t flags = exo_spin_lock_irqsave(&pci_config_lock);
    uint32_t cap = pci_read32_locked(bdf, capability);
    uint32_t command_reg = pci_read32_locked(bdf, 4);
    uint16_t control = (uint16_t)(cap >> 16);
    bool wide = (control & (1U << 7)) != 0;
    bool masking = (control & (1U << 8)) != 0;
    unsigned data_offset = capability + (wide ? 12U : 8U);
    unsigned mask_offset = capability + (wide ? 16U : 12U);
    if (cap == UINT32_MAX || (uint8_t)cap != 5 || command_reg == UINT32_MAX ||
        (control & 1U) || data_offset + 4U > 256U ||
        (masking && mask_offset + 8U > 256U)) {
        exo_spin_unlock_irqrestore(&pci_config_lock, flags);
        return false;
    }

    uint16_t command = (uint16_t)command_reg;
    uint8_t addr_offset = capability + 4U;
    uint8_t upper_offset = capability + 8U;
    uint32_t old_addr = pci_read32_locked(bdf, addr_offset);
    uint32_t old_upper = wide ? pci_read32_locked(bdf, upper_offset) : 0;
    uint16_t old_data = (uint16_t)pci_read32_locked(bdf, (uint8_t)data_offset);
    uint32_t old_mask = masking ? pci_read32_locked(bdf, (uint8_t)mask_offset) : 0;
    uint32_t address = 0xFEE00000U | ((uint32_t)apic_id << 12);

    pci_write32_locked(bdf, addr_offset, address);
    if (wide) pci_write32_locked(bdf, upper_offset, 0);
    pci_write16_locked(bdf, (uint8_t)data_offset, vector);
    if (masking) pci_write32_locked(bdf, (uint8_t)mask_offset, old_mask & ~1U);
    pci_write16_locked(bdf, 4, command | (1U << 10));
    uint16_t enabled = (control & ~(7U << 4)) | 1U;
    bool ready = pci_read32_locked(bdf, addr_offset) == address &&
        (!wide || pci_read32_locked(bdf, upper_offset) == 0) &&
        (uint16_t)pci_read32_locked(bdf, (uint8_t)data_offset) == vector &&
        (!masking || pci_read32_locked(bdf, (uint8_t)mask_offset) == (old_mask & ~1U)) &&
        ((uint16_t)pci_read32_locked(bdf, 4) & (1U << 10));
    if (ready) {
        pci_write16_locked(bdf, capability + 2U, enabled);
        uint32_t result = pci_read32_locked(bdf, capability);
        ready = result != UINT32_MAX && (uint16_t)(result >> 16) == enabled;
    }
    if (!ready) {
        pci_write16_locked(bdf, capability + 2U, control);
        pci_write32_locked(bdf, addr_offset, old_addr);
        if (wide) pci_write32_locked(bdf, upper_offset, old_upper);
        pci_write16_locked(bdf, (uint8_t)data_offset, old_data);
        if (masking) pci_write32_locked(bdf, (uint8_t)mask_offset, old_mask);
        pci_write16_locked(bdf, 4, command);
    }
    exo_spin_unlock_irqrestore(&pci_config_lock, flags);
    return ready;
}

static bool pci_enable_command_bits(uint16_t bdf, uint16_t bits) {
    uint32_t address = 0x80000000U | ((uint32_t)bdf << 8) | 4U;
    uint16_t command;
    uint64_t flags = exo_spin_lock_irqsave(&pci_config_lock);
    __asm__ volatile ("outl %0, %1" : : "a"(address), "Nd"((uint16_t)0xCF8) : "memory");
    __asm__ volatile ("inw %1, %0" : "=a"(command) : "Nd"((uint16_t)0xCFC));
    if (command == UINT16_MAX) {
        exo_spin_unlock_irqrestore(&pci_config_lock, flags);
        return false;
    }
    command |= bits;
    __asm__ volatile ("outw %0, %1" : : "a"(command), "Nd"((uint16_t)0xCFC) : "memory");
    __asm__ volatile ("inw %1, %0" : "=a"(command) : "Nd"((uint16_t)0xCFC));
    exo_spin_unlock_irqrestore(&pci_config_lock, flags);
    return command != UINT16_MAX && (command & bits) == bits;
}

bool pci_enable_memory(uint16_t bdf) { return pci_enable_command_bits(bdf, 2U); }
bool pci_enable_bus_master(uint16_t bdf) { return pci_enable_command_bits(bdf, 6U); }
