#include "ahci.h"
#include "ahci_dma.h"
#include "block.h"
#include "console.h"
#include "mm/pmm.h"
#include "mmu.h"
#include "pci.h"
#include "size_arch.h"

#define AHCI_CLASS 0x01060100U
#ifndef AHCI_PROBE_VADDR
#define AHCI_PROBE_VADDR X86_AHCI_PROBE_VADDR
#endif
#define AHCI_PORT_BASE 0x100U
#define AHCI_PORT_STRIDE 0x80U
#define AHCI_MAX_PAGES 3U

static bool overlaps_ram(const struct boot_info *info, uint64_t start, uint64_t end) {
    for (uint32_t i = 0; i < info->mmap_count && i < 64; i++) {
        const struct e820_entry *entry = &info->mmap[i];
        if (entry->type == E820_RESERVED || entry->len == 0) continue;
        uint64_t limit = entry->base + entry->len;
        if (limit < entry->base) return true;
        if (start < limit && entry->base < end) return true;
    }
    return false;
}

static bool map_through(uint64_t pml4, uint64_t phys, size_t bytes, unsigned *mapped) {
    unsigned pages = (unsigned)((bytes + PAGE_SIZE - 1) / PAGE_SIZE);
    if (pages > AHCI_MAX_PAGES) return false;
    while (*mapped < pages) {
        uint64_t offset = (uint64_t)*mapped * PAGE_SIZE;
        if (!mmu_map_page(pml4, AHCI_PROBE_VADDR + offset, phys + offset,
                          MMU_MAP_READ | MMU_MAP_NOCACHE)) return false;
        (*mapped)++;
    }
    return true;
}

static void unmap_pages(uint64_t pml4, unsigned mapped) {
    for (unsigned i = 0; i < mapped; i++)
        mmu_unmap_page(pml4, AHCI_PROBE_VADDR + (uint64_t)i * PAGE_SIZE);
}

static bool probe_controller(const struct boot_info *info, uint16_t bdf) {
    uint32_t command = pci_config_read32(bdf, 0x04);
    uint32_t bar = pci_config_read32(bdf, 0x24);
    uint64_t base = bar & ~0xFULL;
    uint64_t page = base & ~(PAGE_SIZE - 1);
    size_t offset = (size_t)(base - page);
    if ((bar & 0xFU) != 0 || !base || bar == UINT32_MAX ||
        page < PMM_MAX_PHYS || page + AHCI_MAX_PAGES * PAGE_SIZE > 0x100000000ULL ||
        overlaps_ram(info, page, page + AHCI_MAX_PAGES * PAGE_SIZE)) {
        kprint("[AHCI] BAR5 unavailable or unsafe.\n");
        return false;
    }
    if (!(command & 2U) && !pci_enable_memory(bdf)) {
        kprint("[AHCI] Could not enable memory decoding.\n");
        return false;
    }
    uint64_t pml4 = mmu_current_space();
    unsigned mapped = 0;
    if (!map_through(pml4, page, offset + AHCI_PORT_BASE, &mapped)) {
        kprint("[AHCI] MMIO mapping failed.\n");
        unmap_pages(pml4, mapped);
        return false;
    }
    volatile const uint32_t *regs = (volatile const uint32_t *)(uintptr_t)
                                    (AHCI_PROBE_VADDR + offset);
    uint32_t cap = regs[0];
    uint32_t ports = regs[0x0C / 4];
    uint32_t version = regs[0x10 / 4];
    uint32_t count = (cap & 31U) + 1U;
    uint32_t valid_ports = count == 32 ? UINT32_MAX : (1U << count) - 1U;
    if (cap == UINT32_MAX || !version || version == UINT32_MAX ||
        !ports || (ports & ~valid_ports)) {
        kprint("[AHCI] Invalid controller registers.\n");
        unmap_pages(pml4, mapped);
        return false;
    }

    kprint("[AHCI] bdf="); kprint_hex(bdf);
    kprint(" version="); kprint_hex(version);
    kprint(" cap="); kprint_hex(cap);
    kprint(" slots="); kprint_hex(((cap >> 8) & 31U) + 1U);
    kprint(" pi="); kprint_hex(ports); kprint("\n");
    uint8_t msi_offset;
    if (pci_find_capability(bdf, 0x05, &msi_offset)) {
        kprint("[AHCI] MSI capability offset="); kprint_hex(msi_offset); kprint("\n");
    }
    bool devices_present = false;
    for (uint32_t port = 0; port < 32; port++) {
        if (!(ports & (1U << port))) continue;
        size_t reg_offset = AHCI_PORT_BASE + port * AHCI_PORT_STRIDE + 0x28U;
        if (!map_through(pml4, page, offset + reg_offset + sizeof(uint32_t), &mapped)) {
            kprint("[AHCI] Port mapping failed.\n");
            unmap_pages(pml4, mapped);
            return false;
        }
        uint32_t status = regs[reg_offset / 4];
        kprint("[AHCI] port="); kprint_hex(port);
        kprint(" ssts="); kprint_hex(status); kprint("\n");
        if ((status & 0xFU) != 0) devices_present = true;
    }
    unmap_pages(pml4, mapped);
    if (devices_present && !ahci_attach_controller(bdf, bar, ports)) {
        kprint("[BLOCK] Uninspectable AHCI controller or port.\n");
        block_report_uninspectable();
    }
    return true;
}

bool ahci_discover_storage(const struct boot_info *info) {
    unsigned found = 0, inspected = 0;
    bool ide_seen = false, legacy_ide = false;
    for (uint32_t bus = 0; bus < 256; bus++) {
        for (uint32_t device = 0; device < 32; device++) {
            for (uint32_t function = 0; function < 8; function++) {
                uint16_t bdf = (uint16_t)((bus << 8) | (device << 3) | function);
                if ((pci_config_read32(bdf, 0) & 0xFFFFU) == 0xFFFFU) continue;
                uint32_t class_code = pci_config_read32(bdf, 8);
                if (class_code == UINT32_MAX) {
                    kprint("[BLOCK] Uninspectable PCI function.\n");
                    block_report_uninspectable();
                    continue;
                }
                if ((class_code & 0xFFFF0000U) == 0x06040000U) {
                    uint32_t buses = pci_config_read32(bdf, 0x18);
                    uint8_t primary = (uint8_t)buses;
                    uint8_t secondary = (uint8_t)(buses >> 8);
                    uint8_t subordinate = (uint8_t)(buses >> 16);
                    if (primary != bus || secondary <= bus || secondary > subordinate) {
                        kprint("[BLOCK] Uninspectable PCI bridge.\n");
                        block_report_uninspectable();
                    }
                    continue;
                }
                if ((class_code & 0xFFFF0000U) == 0x0C030000U) {
                    kprint("[BLOCK] Uninspectable USB controller.\n");
                    block_report_uninspectable();
                    continue;
                }
                if ((class_code >> 24) != 0x01) continue;
                if ((class_code & 0xFFFF0000U) == 0x01010000U) {
                    if (ide_seen || (class_code & 0x00000500U) ||
                        !(pci_config_read32(bdf, 4) & 1U)) {
                        kprint("[BLOCK] Uninspectable IDE controller.\n");
                        block_report_uninspectable();
                        legacy_ide = false;
                    } else {
                        legacy_ide = true;
                    }
                    ide_seen = true;
                    continue;
                }
                if ((class_code & 0xFFFFFF00U) != AHCI_CLASS) {
                    kprint("[BLOCK] Uninspectable PCI storage controller.\n");
                    block_report_uninspectable();
                    continue;
                }
                found++;
                if (probe_controller(info, bdf)) inspected++;
                else {
                    kprint("[BLOCK] Uninspectable AHCI controller.\n");
                    block_report_uninspectable();
                }
            }
        }
    }
    if (!found) kprint("[AHCI] No controller detected.\n");
    else if (inspected) kprint("[AHCI] Controller discovery complete.\n");
    else kprint("[AHCI] No controller inspected.\n");
    return legacy_ide;
}
