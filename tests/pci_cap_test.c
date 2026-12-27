#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "pci.h"

static uint32_t config[64];
static int drop_offset = -1;

uint32_t pci_test_read32(uint16_t bdf, uint8_t offset) {
    assert(bdf == 0x100 && !(offset & 3));
    return config[offset / 4];
}

void pci_test_write32(uint16_t bdf, uint8_t offset, uint32_t value) {
    assert(bdf == 0x100 && !(offset & 3));
    if (drop_offset == offset) {
        drop_offset = -1;
        return;
    }
    config[offset / 4] = value;
}

void pci_test_write16(uint16_t bdf, uint8_t offset, uint16_t value) {
    assert(bdf == 0x100 && !(offset & 1));
    if (drop_offset == offset) {
        drop_offset = -1;
        return;
    }
    unsigned shift = (offset & 2U) * 8U;
    config[offset / 4] = (config[offset / 4] & ~(0xffffU << shift)) |
                         ((uint32_t)value << shift);
}

uint64_t arch_irq_save(void) { return 0; }
void arch_irq_restore(uint64_t flags) { (void)flags; }
void arch_cpu_pause(void) { assert(0); }

static void reset_msi(uint16_t control) {
    memset(config, 0, sizeof(config));
    config[4 / 4] = (1U << 20) | 7U;
    config[0x34 / 4] = 0x40;
    config[0x40 / 4] = 5U | ((uint32_t)control << 16);
    config[0x44 / 4] = 0x12345000;
    config[0x48 / 4] = 0xaaaa1234;
    config[0x4c / 4] = 0xbbbb5678;
    config[0x50 / 4] = 0x11111111;
    drop_offset = -1;
}

int main(void) {
    uint8_t offset = 0;
    assert(!pci_find_capability(0x100, 5, &offset));
    config[4 / 4] = 1U << 20;
    config[0x34 / 4] = 0x43;
    config[0x40 / 4] = 1U | (0x50U << 8);
    config[0x50 / 4] = 5U;
    assert(pci_find_capability(0x100, 5, &offset) && offset == 0x50);
    assert(!pci_find_capability(0x100, 5, 0));
    config[0x50 / 4] = 1U | (0x40U << 8);
    assert(!pci_find_capability(0x100, 5, &offset));
    config[0x40 / 4] = 1U | (0x3cU << 8);
    assert(!pci_find_capability(0x100, 5, &offset));
    config[0x40 / 4] = UINT32_MAX;
    assert(!pci_find_capability(0x100, 5, &offset));
    config[0x0c / 4] = 2U << 16;
    assert(!pci_find_capability(0x100, 5, &offset));
    memset(config, 0, sizeof(config));
    config[4 / 4] = UINT32_MAX;
    assert(!pci_find_capability(0x100, 5, &offset));

    reset_msi(7U << 4);
    assert(pci_enable_msi(0x100, 0x40, 3, 43));
    assert(config[0x44 / 4] == 0xfee03000);
    assert(config[0x48 / 4] == 0xaaaa002b);
    assert((config[0x40 / 4] >> 16) == 1);
    assert(config[4 / 4] == ((1U << 20) | 0x407U));
    assert(!pci_enable_msi(0x100, 0x40, 3, 43));

    reset_msi(1U << 8);
    config[0x4c / 4] = 0xbbbb5679;
    assert(pci_enable_msi(0x100, 0x40, 0, 43));
    assert(config[0x48 / 4] == 0xaaaa002b);
    assert(config[0x4c / 4] == 0xbbbb5678);

    reset_msi((1U << 7) | (1U << 8));
    assert(pci_enable_msi(0x100, 0x40, 0, 43));
    assert(config[0x44 / 4] == 0xfee00000);
    assert(config[0x48 / 4] == 0);
    assert(config[0x4c / 4] == 0xbbbb002b);
    assert(config[0x50 / 4] == 0x11111110);
    assert((config[0x40 / 4] >> 16) == ((1U << 7) | (1U << 8) | 1U));

    reset_msi((1U << 7) | (1U << 8));
    uint32_t original[64];
    memcpy(original, config, sizeof(config));
    drop_offset = 0x44;
    assert(!pci_enable_msi(0x100, 0x40, 0, 43));
    assert(!memcmp(original, config, sizeof(config)));
    drop_offset = 0x42;
    assert(!pci_enable_msi(0x100, 0x40, 0, 43));
    assert(!memcmp(original, config, sizeof(config)));
    assert(!pci_enable_msi(0x100, 0x40, 0, 31));
    config[0x34 / 4] = 0xf8;
    config[0xf8 / 4] = 5U | ((1U << 7) << 16);
    assert(!pci_enable_msi(0x100, 0xf8, 0, 43));
    return 0;
}
