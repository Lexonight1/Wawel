#include <stdint.h>

extern unsigned char ahci_test_mmio[3 * 4096];
#define AHCI_PROBE_VADDR ((uint64_t)(uintptr_t)ahci_test_mmio)
