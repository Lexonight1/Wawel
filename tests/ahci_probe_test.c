#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "ahci.h"
#include "mmu.h"

_Alignas(4096) unsigned char ahci_test_mmio[3 * 4096];
static bool present;
static uint32_t command, bar, class_code, buses;
static int maps, unmaps, fail_at;
static char log_text[8192];
static size_t log_size;
static unsigned uninspectable;
static bool memory_enable_ok;

void block_report_uninspectable(void) { uninspectable++; }
bool pci_find_capability(uint16_t bdf, uint8_t id, uint8_t *offset) {
    (void)bdf;
    (void)id;
    (void)offset;
    return false;
}
bool pci_enable_memory(uint16_t bdf) {
    assert(bdf == 0x100);
    if (memory_enable_ok) command |= 2;
    return memory_enable_ok;
}
bool ahci_attach_controller(uint16_t bdf, uint32_t bar, uint32_t ports) {
    assert(bdf == 0x100 && bar == 0xF0000000 && ports == 1);
    return false;
}

uint32_t pci_config_read32(uint16_t bdf, uint8_t offset) {
    if (!present || bdf != 0x100) return UINT32_MAX;
    if (offset == 0) return 0x12348086;
    if (offset == 4) return command;
    if (offset == 8) return class_code;
    if (offset == 0x18) return buses;
    if (offset == 0x24) return bar;
    assert(false);
    return 0;
}

uint64_t mmu_current_space(void) { return 0x1000; }

bool mmu_map_page(uint64_t root, uint64_t virt, uint64_t phys, uint64_t flags) {
    assert(root == 0x1000 && virt == (uint64_t)(uintptr_t)ahci_test_mmio + maps * 4096);
    assert(phys == 0xF0000000ULL + maps * 4096);
    assert(flags == (MMU_MAP_READ | MMU_MAP_NOCACHE));
    if (maps == fail_at) return false;
    maps++;
    return true;
}

void mmu_unmap_page(uint64_t root, uint64_t virt) {
    assert(root == 0x1000 && virt == (uint64_t)(uintptr_t)ahci_test_mmio + unmaps * 4096);
    unmaps++;
}

void kprint(const char *text) {
    size_t len = strlen(text);
    assert(log_size + len < sizeof(log_text));
    memcpy(log_text + log_size, text, len + 1);
    log_size += len;
}

void kprint_hex(uint64_t value) { (void)value; }

static void reset(void) {
    memset(ahci_test_mmio, 0, sizeof(ahci_test_mmio));
    memset(log_text, 0, sizeof(log_text));
    log_size = 0;
    uninspectable = 0;
    maps = unmaps = 0;
    fail_at = -1;
    present = true;
    command = 2;
    bar = 0xF0000000;
    class_code = 0x01060100;
    buses = 0;
    memory_enable_ok = false;
}

int main(void) {
    struct boot_info info = { .mmap_count = 1 };
    info.mmap[0] = (struct e820_entry){ .base = 0, .len = 1ULL << 30,
                                        .type = E820_USABLE };
    reset();
    present = false;
    ahci_discover_storage(&info);
    assert(!maps && !uninspectable && strstr(log_text, "No controller"));

    reset();
    uint32_t *regs = (uint32_t *)(void *)ahci_test_mmio;
    regs[0] = 31U | (31U << 8);
    regs[0x0C / 4] = UINT32_MAX;
    regs[0x10 / 4] = 0x10000;
    ahci_discover_storage(&info);
    assert(maps == 2 && unmaps == 2 && !uninspectable && strstr(log_text, "discovery complete"));

    reset();
    regs[0] = 0;
    regs[0x0C / 4] = 1;
    regs[0x10 / 4] = 0x10000;
    regs[(0x100 + 0x28) / 4] = 0x113;
    ahci_discover_storage(&info);
    assert(uninspectable == 1 && strstr(log_text, "Uninspectable AHCI controller or port"));

    reset();
    regs[0] = 0;
    regs[0x0C / 4] = 2;
    regs[0x10 / 4] = 0x10000;
    ahci_discover_storage(&info);
    assert(maps == 1 && unmaps == 1 && uninspectable == 1 && strstr(log_text, "Invalid controller"));

    reset();
    regs[0x0C / 4] = 1;
    ahci_discover_storage(&info);
    assert(maps == 1 && unmaps == 1 && strstr(log_text, "Invalid controller"));

    reset();
    command = 0;
    ahci_discover_storage(&info);
    assert(!maps && strstr(log_text, "Could not enable memory decoding"));

    reset();
    command = 0;
    memory_enable_ok = true;
    regs[0] = 0;
    regs[0x0C / 4] = 1;
    regs[0x10 / 4] = 0x10000;
    ahci_discover_storage(&info);
    assert(command == 2 && maps == 1 && uninspectable == 0);

    reset();
    info.mmap[0].base = 0xF0000000;
    info.mmap[0].len = 4096;
    ahci_discover_storage(&info);
    assert(!maps && strstr(log_text, "unsafe"));
    info.mmap[0].base = 0;
    info.mmap[0].len = 1ULL << 30;

    reset();
    regs[0] = 31;
    regs[0x0C / 4] = 1U << 31;
    regs[0x10 / 4] = 0x10000;
    fail_at = 1;
    ahci_discover_storage(&info);
    assert(maps == 1 && unmaps == 1 && strstr(log_text, "Port mapping failed"));

    reset();
    class_code = 0x01080200;
    ahci_discover_storage(&info);
    assert(uninspectable == 1 && strstr(log_text, "Uninspectable PCI storage controller"));

    reset();
    class_code = 0x0C033000;
    ahci_discover_storage(&info);
    assert(uninspectable == 1 && strstr(log_text, "Uninspectable USB controller"));

    reset();
    class_code = 0x06040000;
    ahci_discover_storage(&info);
    assert(uninspectable == 1 && strstr(log_text, "Uninspectable PCI bridge"));
    buses = 0x00020201;
    uninspectable = 0;
    ahci_discover_storage(&info);
    assert(uninspectable == 0);

    reset();
    class_code = 0x01018000;
    command = 1;
    assert(ahci_discover_storage(&info));
    assert(uninspectable == 0);
    command = 0;
    assert(!ahci_discover_storage(&info));
    assert(uninspectable == 1);
    reset();
    class_code = 0x01018500;
    command = 1;
    assert(!ahci_discover_storage(&info));
    assert(uninspectable == 1);
    reset();
    class_code = UINT32_MAX;
    ahci_discover_storage(&info);
    assert(uninspectable == 1);
    return 0;
}
